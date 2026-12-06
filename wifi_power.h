#pragma once
// wifi_power.h v1.0 (2026-12-06) - link-aware Wi-Fi power control for common/wifi-power.yaml.
// Place next to the device yamls.
//
// Two things are steered, once every 10 s:
//   1. Radio sleep (the heat): "save" = modem sleep between beacons (WIFI_PS_MIN_MODEM),
//      "awake" = receiver always on (WIFI_PS_NONE). An always-on receiver is what heats the chip
//      (24GHz-1: 154 F -> 115 F from this alone), so the unit sleeps whenever the link is healthy.
//   2. Transmit power: follows the smoothed signal. Sending is short bursts, so a high power costs
//      almost no heat; it is raised early because the router hears these units 10-15 dB weaker
//      than they hear the router.
// The radio never goes above the yaml output_power (measured 2026-12-06: set 20 with a 17 dBm start-up value
// answered OK and stayed 17), so every device starts at 20dB and this code lowers it.
// The unit goes "awake" by itself when the link shows trouble WHILE saving:
//   - the Wi-Fi link is lost, or
//   - Home Assistant's connection drops 3 times within 30 min, or
//   - the smoothed signal falls under -72 dBm (back to save at -67 or better).
// After trouble it stays awake 2 h, then 4, 8, 16, 24 h on repeats (strikes, remembered over
// restarts); one strike is forgiven per clean 24 h of saving.
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <esp_wifi.h>
#include "esphome/core/defines.h"
#include "esphome/core/log.h"
#include "esphome/components/wifi/wifi_component.h"
#ifdef USE_API
#include "esphome/components/api/api_server.h"
#endif

struct NuWifiPower {
  static constexpr uint32_t TICK_S = 10;
  static constexpr uint32_t BOOT_AWAKE_S = 300;      // stay awake after boot (first sync, OTA follow-up)
  static constexpr float WEAK_DBM = -72.0f;          // under this: awake
  static constexpr float GOOD_DBM = -67.0f;          // at or over this: may save again
  static constexpr uint32_t API_WINDOW_S = 1800;     // 3 API drops inside this = trouble
  static constexpr uint32_t CLEAN_S = 86400;         // clean saving time that forgives one strike

  uint32_t up_s = 0;            // seconds since boot (counted, no millis() wrap)
  float ema = NAN;              // smoothed signal, dBm
  float tx = NAN;               // transmit power now, dBm
  bool save = false;            // radio sleep on
  bool weak = false;
  uint32_t hold_until_s = 0;    // awake until (trouble hold)
  uint32_t hold_len_h = 0;
  const char *hold_why = "";
  uint32_t save_since_s = 0;
  uint32_t api_drop_s[3] = {0, 0, 0};
  bool was_wifi = false, was_api = false;
  int last_ps = -1;
  float last_tx_set = NAN;
  int8_t last_got = -1;
  bool last_save_logged = false;
  char status[40] = "";

  // Returns true when the status text changed. strikes is the caller's remembered counter.
  bool tick(bool enabled, float tx_min, float tx_max, int &strikes) {
    up_s += TICK_S;
    auto *w = esphome::wifi::global_wifi_component;
    const bool wifi_ok = w->is_connected();
    bool api_ok = true;
#ifdef USE_API
    api_ok = esphome::api::global_api_server != nullptr && esphome::api::global_api_server->is_connected();
#endif
    if (wifi_ok) {
      const float r = w->wifi_rssi();
      if (r < 0.0f && r > -110.0f) ema = std::isnan(ema) ? r : ema + 0.15f * (r - ema);
    }
    const bool wifi_lost = was_wifi && !wifi_ok;
    const bool api_lost = was_api && !api_ok && wifi_ok;
    was_wifi = wifi_ok;
    was_api = api_ok;

    char buf[40];
    if (!enabled) {
      // Switch off = the old fixed behaviour: receiver always on, power left where it is.
      save = false;
      apply_ps();
      snprintf(buf, sizeof(buf), "off (always awake)");
      return set_status(buf);
    }

    // ---- trouble while saving -> awake, with a hold that doubles on repeats ----
    if (save) {
      const char *why = nullptr;
      if (wifi_lost) why = "Wi-Fi lost";
      if (api_lost) {
        api_drop_s[0] = api_drop_s[1];
        api_drop_s[1] = api_drop_s[2];
        api_drop_s[2] = up_s;
        if (api_drop_s[0] != 0 && up_s - api_drop_s[0] <= API_WINDOW_S) why = "HA drops";
      }
      if (why != nullptr) {
        if (strikes < 5) strikes++;
        static const uint8_t HOURS[5] = {2, 4, 8, 16, 24};
        hold_len_h = HOURS[strikes - 1];
        hold_until_s = up_s + hold_len_h * 3600UL;
        hold_why = why;
        api_drop_s[0] = api_drop_s[1] = api_drop_s[2] = 0;
        save = false;
      } else if (strikes > 0 && up_s - save_since_s >= CLEAN_S) {
        strikes--;
        save_since_s = up_s;
      }
    }

    // ---- weak signal, with a 5 dB gap so it does not flap ----
    if (!std::isnan(ema)) {
      if (ema < WEAK_DBM) weak = true;
      else if (ema >= GOOD_DBM) weak = false;
    }

    const bool booting = up_s < BOOT_AWAKE_S;
    const bool holding = up_s < hold_until_s;
    const bool want_save = wifi_ok && !booting && !holding && !weak && !std::isnan(ema);
    if (want_save && !save) save_since_s = up_s;
    if (!want_save && wifi_ok) save = false;      // (a lost link keeps its state for the trouble check)
    if (want_save) save = true;
    apply_ps();

    // ---- transmit power: 8.5 dBm at -40, 20 dBm at -60 and weaker; full power while holding ----
    float target = tx_max;
    if (!holding && !weak && wifi_ok && !std::isnan(ema)) target = 8.5f + (-40.0f - ema) * 0.575f;
    if (target < tx_min) target = tx_min;
    if (target > tx_max) target = tx_max;
    if (std::isnan(tx)) tx = target;
    else if (target > tx) tx = (target - tx > 1.0f) ? tx + 1.0f : target;      // up 1 dB per pass
    else if (target < tx) tx = (tx - target > 0.25f) ? tx - 0.25f : target;    // down slowly
    if (std::isnan(last_tx_set) || fabsf(tx - last_tx_set) >= 0.5f || up_s % 60 < TICK_S) {
      const esp_err_t rc = esp_wifi_set_max_tx_power((int8_t) lroundf(tx * 4.0f));
      last_tx_set = tx;
      int8_t got = 0;
      esp_wifi_get_max_tx_power(&got);
      wifi_ps_type_t ps = WIFI_PS_NONE;
      esp_wifi_get_ps(&ps);
      if (got != last_got || save != last_save_logged) {
        last_got = got;
        last_save_logged = save;
        ESP_LOGI("wifi_power", "signal %.1f dBm, tx want %.2f (rc %d) radio %.2f, target %.2f, sleep %d, strikes %d, %s",
               ema, tx, (int) rc, got * 0.25f, target, (int) ps, strikes, save ? "save" : "awake");
      }
    }

    if (save) snprintf(buf, sizeof(buf), "save");
    else if (!wifi_ok) snprintf(buf, sizeof(buf), "awake: no Wi-Fi");
    else if (holding) snprintf(buf, sizeof(buf), "awake: %s, %uh hold", hold_why, (unsigned) hold_len_h);
    else if (weak) snprintf(buf, sizeof(buf), "awake: weak signal");
    else snprintf(buf, sizeof(buf), "awake: start-up");
    return set_status(buf);
  }

  void apply_ps() {
    // Re-asserted every pass: ESPHome sets its configured mode again on each connect.
    const wifi_ps_type_t want = save ? WIFI_PS_MIN_MODEM : WIFI_PS_NONE;
    if ((int) want != last_ps || up_s % 60 < TICK_S) {
      if (esp_wifi_set_ps(want) == ESP_OK) last_ps = (int) want;
    }
  }

  bool set_status(const char *s) {
    if (strcmp(s, status) == 0) return false;
    strncpy(status, s, sizeof(status) - 1);
    status[sizeof(status) - 1] = 0;
    return true;
  }
};

// The one instance (kept here: a yaml global cannot hold a type from an included header).
static inline NuWifiPower &nu_wp() {
  static NuWifiPower wp;
  return wp;
}
