// Nu-AQI Desk: outdoor weather + air quality from Open-Meteo.com (free, no account), v0.4.0
//  * The browser page looks up the city; the unit only stores name + coordinates (2 decimals, ~1 km).
//  * Fetching runs in its own task (stack in PSRAM), so a slow connection never stops the screen.
//  * HTTPS with certificate check; TLS buffers are in PSRAM (internal RAM is this board's limit).
//  * No location saved = no requests at all.
#pragma once
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <mutex>
#include <string>
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_sntp.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/task.h"
#include "esphome/components/json/json_util.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"
#include "esphome/core/preferences.h"
#include "esphome/core/time.h"
#include "nu_desk.h"
#include "nu_tz.h"

namespace nuwx {
static const char *const TAG = "weather";
struct Loc { char name[48]; float lat; float lon; uint8_t set; };
struct Day { long date; int code; float hi, lo, pop; };
struct Data {
  bool ok = false; uint32_t at = 0;          // millis() of the last good fetch
  float t = NAN, feels = NAN, rh = NAN, wind = NAN; int code = -1; bool day = true;
  Day d[4]{}; int days = 0;
  bool aq_ok = false; uint32_t aq_at = 0; float aqi = NAN, pm25 = NAN;
};
// v0.17.0: the last dawn and dusk (Unix time), kept over a power cut. kind: 0 none yet, 1 normal, 2 never dark, 3 never light
struct Sun { int64_t dawn, dusk; uint8_t kind; };
// v0.18.0: the clock follows the time zone of the weather location; kept over a power cut
struct Zone { char name[40]; int32_t off; uint8_t fixed; };       // off = seconds behind UTC (POSIX sign), fixed = use it instead of the rule
struct State {
  Zone zone{}; bool zone_new = false; esphome::ESPPreferenceObject zone_pref;
  Sun sun{}; bool sun_new = false; esphome::ESPPreferenceObject sun_pref;
  std::mutex mu; Loc loc{}; Data data; uint32_t gen = 0;
  std::atomic<bool> online{false}; TaskHandle_t task = nullptr;
  esphome::ESPPreferenceObject pref; bool loaded = false;
};
inline State &st() { static State s; return s; }

static const uint32_t MAX_AGE = 2 * 3600 * 1000UL, AQ_MAX_AGE = 3 * 3600 * 1000UL;
inline Loc loc() { std::lock_guard<std::mutex> l(st().mu); return st().loc; }
// a copy with anything too old blanked
inline Data get() {
  std::lock_guard<std::mutex> l(st().mu);
  Data &o = st().data; uint32_t now = esphome::millis();
  // dropped for good once too old: millis() wraps after 49 days and old data would look new again
  if (o.ok && now - o.at > MAX_AGE) o.ok = false;
  if (o.aq_ok && now - o.aq_at > AQ_MAX_AGE) o.aq_ok = false;
  Data d = o;
  if (!d.aq_ok) d.aqi = d.pm25 = NAN;
  return d;
}

inline bool fetch(const char *url, std::string &body) {
  esp_http_client_config_t c{};
  c.url = url; c.timeout_ms = 10000; c.buffer_size = 1024; c.buffer_size_tx = 1024;
  c.crt_bundle_attach = esp_crt_bundle_attach;
  esp_http_client_handle_t h = esp_http_client_init(&c);
  if (h == nullptr) return false;
  body.clear(); body.reserve(6144);          // over 4 KB: lands in PSRAM
  int status = 0; esp_err_t e = esp_http_client_open(h, 0);
  bool ok = false;
  if (e == ESP_OK) {
    int64_t hl = esp_http_client_fetch_headers(h);
    if (hl < 0) ESP_LOGW(TAG, "no answer: %lld, errno %d", (long long) hl, esp_http_client_get_errno(h));
    status = esp_http_client_get_status_code(h);
    char b[512]; int n;
    while ((n = esp_http_client_read(h, b, sizeof(b))) > 0 && body.size() < 12000) body.append(b, n);
    ok = status == 200 && n == 0 && !body.empty();
  }
  esp_http_client_close(h); esp_http_client_cleanup(h);
  if (!ok) ESP_LOGW(TAG, "request failed: %s, status %d", esp_err_to_name(e), status);
  return ok;
}
inline float num(JsonVariant v) { return v.is<float>() ? v.as<float>() : NAN; }

// Open-Meteo gives sunrise and sunset (sun 0.83 degrees below the horizon). Dawn and dusk are first and last
// light, sun 6 degrees below: the extra minutes follow from the latitude and the date.
inline Sun dawn_dusk(int64_t rise, int64_t set, float lat, float lon, long day) {
  const double R = M_PI / 180;
  double g = 2 * M_PI * fmod(day + 0.5, 365.2425) / 365.2425;        // days since 1970-01-01
  double dec = 0.006918 - 0.399912 * cos(g) + 0.070257 * sin(g) - 0.006758 * cos(2 * g) + 0.000907 * sin(2 * g)
             - 0.002697 * cos(3 * g) + 0.00148 * sin(3 * g);
  double la = std::max(-89.9, std::min(89.9, (double) lat)) * R;
  auto cosh_ = [&](double alt) { return (sin(alt * R) - sin(la) * sin(dec)) / (cos(la) * cos(dec)); };
  double c6 = cosh_(-6), c0 = cosh_(-0.833);
  Sun s{};
  if (c6 <= -1) { s.kind = 2; return s; }
  if (c6 >= 1) { s.kind = 3; return s; }
  double h6 = acos(c6) / R * 240;                                     // seconds from noon
  s.kind = 1;
  if (rise > 0 && set > rise && set - rise < 86000 && fabs(c0) < 1) {
    int64_t x = (int64_t) (h6 - acos(c0) / R * 240);
    s.dawn = rise - x; s.dusk = set + x;
  } else {                                                            // the sun does not rise or set that day
    int64_t noon = (int64_t) day * 86400 + 43200 - (int64_t) (lon * 240);
    s.dawn = noon - (int64_t) h6; s.dusk = noon + (int64_t) h6;
  }
  return s;
}
inline const esphome::time::ParsedTimezone *zone_rule(const char *name) {
  if (name[0] == 0 || strpbrk(name, "=\n") != nullptr) return nullptr;
  std::string k = std::string("\n") + name + "=";
  const char *p = strstr(nutz::ZONES, k.c_str());
  size_t i = p == nullptr ? 999 : (size_t) atoi(p + k.size());
  return i < sizeof(nutz::RULES) / sizeof(nutz::RULES[0]) ? &nutz::RULES[i] : nullptr;
}
// The rule of the zone, unless the weather service reports another offset than the rule gives today and
// 36 hours either side (a one-off exception such as Cuba 2026-27, a new law, an unknown zone).
inline Zone make_zone(const char *name, int32_t utc_offset, time_t now) {
  Zone z{}; strncpy(z.name, name, sizeof(z.name) - 1); z.off = -utc_offset;
  auto *r = zone_rule(z.name); z.fixed = 1;
  if (r != nullptr)
    for (int h = -36; h <= 36; h += 36)
      if ((esphome::time::is_in_dst(now + h * 3600, *r) ? r->dst_offset_seconds : r->std_offset_seconds) == z.off) z.fixed = 0;
  return z;
}
inline void apply_zone(const Zone &z) {                                  // main loop
  auto *r = zone_rule(z.name); esphome::time::ParsedTimezone t{};
  if (!z.fixed && r != nullptr) t = *r; else t.std_offset_seconds = z.off;
  esphome::time::set_global_tz(t);
  ESP_LOGI(TAG, "clock: %s%s", z.name, z.fixed ? " (offset from the weather service)" : "");
}
inline Zone zone() { std::lock_guard<std::mutex> l(st().mu); return st().zone; }
inline void load_zone() {                                                // at start, before the clock chip is read
  auto &s = st(); Zone z{};
  s.zone_pref = esphome::global_preferences->make_preference<Zone>(0x4E575A31, true);
  if (s.zone_pref.load(&z) && z.name[0] && abs(z.off) <= 15 * 3600) { z.name[sizeof(z.name) - 1] = 0; s.zone = z; apply_zone(z); }
}
// the night in minutes after midnight on this unit's clock; false = no dawn and dusk known, from / to untouched
inline bool sun_night(int &from, int &to) {
  Sun s; { std::lock_guard<std::mutex> l(st().mu); s = st().sun; }
  if (s.kind == 0) return false;
  if (s.kind == 2) { from = to = 0; return true; }
  if (s.kind == 3) { from = 0; to = 1440; return true; }
  auto a = esphome::ESPTime::from_epoch_local((time_t) s.dusk), b = esphome::ESPTime::from_epoch_local((time_t) s.dawn);
  from = a.hour * 60 + a.minute; to = b.hour * 60 + b.minute;
  return true;
}

inline bool get_weather(const Loc &l, uint32_t gen) {
  char u[420];
  snprintf(u, sizeof(u), "https://api.open-meteo.com/v1/forecast?latitude=%.2f&longitude=%.2f"
           "&current=temperature_2m,relative_humidity_2m,apparent_temperature,is_day,weather_code,wind_speed_10m"
           "&daily=weather_code,temperature_2m_max,temperature_2m_min,precipitation_probability_max,sunrise,sunset"
           "&forecast_days=4&timezone=auto&timeformat=unixtime", l.lat, l.lon);
  std::string b;
  if (!fetch(u, b)) return false;
  Data n; Sun sun{}; Zone zn{};
  bool ok = esphome::json::parse_json(b, [&](JsonObject r) -> bool {
    JsonObject c = r["current"], d = r["daily"];
    if (c.isNull() || d.isNull()) return false;
    n.t = num(c["temperature_2m"]); n.feels = num(c["apparent_temperature"]); n.rh = num(c["relative_humidity_2m"]);
    n.wind = num(c["wind_speed_10m"]); n.code = c["weather_code"] | -1; n.day = (c["is_day"] | 1) == 1;
    long off = r["utc_offset_seconds"] | 0L;
    const char *tz = r["timezone"] | ""; time_t now = c["time"] | 0L;
    if (tz[0] && strlen(tz) < sizeof(zn.name) && r["utc_offset_seconds"].is<long>() && labs(off) <= 15 * 3600L && now > 1700000000) zn = make_zone(tz, off, now);
    JsonArray t = d["time"];
    for (int i = 0; i < 4 && i < (int) t.size(); i++) {
      n.d[i].date = (t[i].as<long>() + off) / 86400;     // days since 1970, local
      n.d[i].code = d["weather_code"][i] | -1;
      n.d[i].hi = num(d["temperature_2m_max"][i]); n.d[i].lo = num(d["temperature_2m_min"][i]);
      n.d[i].pop = num(d["precipitation_probability_max"][i]);
      n.days = i + 1;
    }
    if (n.days > 0 && d["sunrise"][0].is<long>() && d["sunset"][0].is<long>())
      sun = dawn_dusk(d["sunrise"][0].as<long>(), d["sunset"][0].as<long>(), l.lat, l.lon, n.d[0].date);
    return !std::isnan(n.t);
  });
  if (!ok) { ESP_LOGW(TAG, "weather answer not understood (%u bytes)", (unsigned) b.size()); return false; }
  std::lock_guard<std::mutex> g(st().mu);
  if (gen != st().gen) return false;                     // the location changed meanwhile
  Data &o = st().data;
  n.aq_ok = o.aq_ok; n.aq_at = o.aq_at; n.aqi = o.aqi; n.pm25 = o.pm25;
  n.ok = true; n.at = esphome::millis(); o = n;
  Zone &z = st().zone;
  if (zn.name[0] && (strcmp(zn.name, z.name) != 0 || zn.fixed != z.fixed || (zn.fixed && zn.off != z.off))) { z = zn; st().zone_new = true; }
  Sun &k = st().sun;
  if (sun.kind && (sun.kind != k.kind || sun.dawn != k.dawn || sun.dusk != k.dusk)) { k = sun; st().sun_new = true; }
  return true;
}
inline bool get_air(const Loc &l, uint32_t gen) {
  char u[220];
  snprintf(u, sizeof(u), "https://air-quality-api.open-meteo.com/v1/air-quality?latitude=%.2f&longitude=%.2f&current=us_aqi,pm2_5", l.lat, l.lon);
  std::string b;
  if (!fetch(u, b)) return false;
  float a = NAN, p = NAN;
  esphome::json::parse_json(b, [&](JsonObject r) -> bool {
    a = num(r["current"]["us_aqi"]); p = num(r["current"]["pm2_5"]); return true; });
  if (std::isnan(a)) return false;
  std::lock_guard<std::mutex> g(st().mu);
  if (gen != st().gen) return false;
  Data &o = st().data; o.aqi = a; o.pm25 = p; o.aq_ok = true; o.aq_at = esphome::millis();
  return true;
}
inline void run(void *) {
  int fails = 0;
  vTaskDelay(pdMS_TO_TICKS(12000));                      // let Wi-Fi, the clock and Home Assistant settle first
  for (;;) {
    Loc l; uint32_t gen;
    { std::lock_guard<std::mutex> g(st().mu); l = st().loc; gen = st().gen; }
    uint32_t wait_s = 5;
    if (l.set && st().online) {
      uint32_t t0 = esphome::millis();
      unsigned low0 = heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL), free0 = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
      bool a = get_weather(l, gen);
      if (!a) { vTaskDelay(pdMS_TO_TICKS(3000)); a = get_weather(l, gen); }
      bool b = get_air(l, gen);
      fails = (a && b) ? 0 : fails + 1;
      wait_s = fails == 0 ? 900 : fails < 4 ? 60 * fails : 900;      // 15 min; after an error 1, 2, 3 min, then 15
      ESP_LOGI(TAG, "weather %s, outdoor air %s, %u ms; internal RAM before %u (lowest %u), after %u (lowest %u); stack left %u", a ? "ok" : "failed",
               b ? "ok" : "failed", (unsigned) (esphome::millis() - t0), free0, low0, (unsigned) heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
               (unsigned) heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL), (unsigned) uxTaskGetStackHighWaterMark(nullptr));
    }
    ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(wait_s * 1000));
  }
}

// ---- main loop only ----
inline void setup() {
  auto &s = st();
  s.pref = esphome::global_preferences->make_preference<Loc>(0x4E575831, true);
  Loc l{};
  if (s.pref.load(&l) && l.set == 1) { l.name[sizeof(l.name) - 1] = 0; std::lock_guard<std::mutex> g(s.mu); s.loc = l; }
  s.sun_pref = esphome::global_preferences->make_preference<Sun>(0x4E575332, true);
  Sun k{};
  if (s.loc.set && s.sun_pref.load(&k) && k.kind <= 3) { std::lock_guard<std::mutex> g(s.mu); s.sun = k; }
}
// v0.19.3: the clock library waits longer after every failed try (up to 150 s), and a new unit fails for as long as
// it waits for its first Wi-Fi. So ask again at once when Wi-Fi is there, then every 20 s until the time is known.
inline void clock_tick(bool online, bool have_time) {
  static uint32_t at = 0; static bool asked = false;
  if (!online || have_time) { asked = false; return; }
  if (asked && millis() - at < 20000UL) return;
  asked = true; at = millis();
  ESP_LOGI("clock", "asking for the time");
  esp_sntp_restart();
}

inline void tick(bool online) {
  auto &s = st();
  bool was = s.online.exchange(online);
  { Sun k; bool save; { std::lock_guard<std::mutex> g(s.mu); save = s.sun_new; s.sun_new = false; k = s.sun; }
    if (save) s.sun_pref.save(&k); }                     // once a day, or for a new location
  { Zone z; bool set; { std::lock_guard<std::mutex> g(s.mu); set = s.zone_new; s.zone_new = false; z = s.zone; }
    if (set) { apply_zone(z); s.zone_pref.save(&z); } }
  if (!s.loc.set) return;
  if (s.task == nullptr) {
    if (online && xTaskCreatePinnedToCoreWithCaps(run, "weather", 12288, nullptr, 1, &s.task, 0, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) {
      s.task = nullptr; ESP_LOGW(TAG, "no memory for the weather task");
    }
  } else if (online && !was) xTaskNotifyGive(s.task);
}
// "45.52,-122.68,Portland, Oregon"; empty = forget the location
inline void set_loc(const std::string &v) {
  Loc l{}; int used = 0;
  if (!v.empty()) {
    if (sscanf(v.c_str(), "%f,%f,%n", &l.lat, &l.lon, &used) < 2 || used == 0 || !(fabsf(l.lat) <= 90) || !(fabsf(l.lon) <= 180)) return;
    int k = 0;
    for (const char *p = v.c_str() + used; *p && k < (int) sizeof(l.name) - 1; p++) if (*p >= 0x20 && *p < 0x7F) l.name[k++] = *p;
    l.set = 1;
  }
  auto &s = st();
  { std::lock_guard<std::mutex> g(s.mu); s.loc = l; s.data = Data{}; s.sun = Sun{}; s.sun_new = true; s.gen++; }
  s.pref.save(&l); esphome::global_preferences->sync();
  if (s.task != nullptr) xTaskNotifyGive(s.task);
}

// WMO weather codes -> words and a Material Symbols icon
inline const char *words(int c) {
  switch (c) {
    case 0: return "Clear"; case 1: return "Mostly clear"; case 2: return "Partly cloudy"; case 3: return "Cloudy";
    case 45: case 48: return "Fog";
    case 51: case 53: case 55: return "Drizzle"; case 56: case 57: return "Icy drizzle";
    case 61: return "Light rain"; case 63: return "Rain"; case 65: return "Heavy rain"; case 66: case 67: return "Icy rain";
    case 71: return "Light snow"; case 73: case 77: return "Snow"; case 75: return "Heavy snow";
    case 80: case 81: return "Showers"; case 82: return "Heavy showers"; case 85: case 86: return "Snow showers";
    case 95: return "Thunderstorm"; case 96: case 99: return "Storm, hail";
  }
  return "";
}
inline bool snow(int c) { return (c >= 71 && c <= 77) || c == 85 || c == 86; }
inline const char *icon(int c, bool day) {
  if (c < 0) return "";
  if (c <= 1) return day ? "\U0000e81a" : "\U0000f159";
  if (c == 2) return day ? "\U0000f172" : "\U0000f174";
  if (c == 3) return "\U0000e2bd";
  if (c == 45 || c == 48) return "\U0000e818";
  if (snow(c)) return "\U0000e2cd";
  if (c >= 95) return "\U0000ebdb";
  return "\U0000f176";
}
inline const char *dayname(long date, bool first) {
  static const char *const D[] = {"Thu", "Fri", "Sat", "Sun", "Mon", "Tue", "Wed"};   // 1970-01-01 was a Thursday
  return first ? "Today" : D[((date % 7) + 7) % 7];
}
// ---- the line under the ring (v0.5.0): steps with the rating, and looks at the air outside
inline const char *advice(int metric, int lvl, float out_aqi) {
  int k = lvl >= 4 ? 2 : lvl == 3 ? 1 : 0;               // Moderate, Sensitive, Unhealthy
  int o = out_aqi > 100 ? 2 : out_aqi <= 50 ? 0 : 1;     // outside: 0 good, 1 fair or unknown, 2 bad
  static const char *const T[4][3][3] = {
    {{"CO2 is rising: open a window soon", "CO2 is high: open a window", "CO2 is very high: open a window now"},
     {"CO2 is rising: open a window soon", "CO2 is high: open a window", "CO2 is very high: open a window now"},
     {"CO2 is rising, but outdoor air is bad", "CO2 is high, but outdoor air is bad", "CO2 is very high: air out briefly"}},
    {{"Particles rising: open a window soon", "Particles high: open a window", "Particles very high: open a window now"},
     {"Particles are rising", "Particles are high", "Particles are very high"},
     {"Particles rising: keep windows shut", "Particles high: keep windows shut", "Particles very high: keep windows shut"}},
    {{"VOCs are rising: open a window soon", "VOCs are high: open a window", "VOCs are very high: open a window now"},
     {"Smells / VOCs are rising", "Smells / VOCs are high", "Smells / VOCs are very high"},
     {"VOCs are rising: keep windows shut", "VOCs are high: keep windows shut", "VOCs are very high: keep windows shut"}},
    {{"NOx is rising: open a window soon", "NOx is high: open a window", "NOx is very high: open a window now"},
     {"NOx is rising", "NOx is high", "NOx is very high"},
     {"NOx is rising: keep windows shut", "NOx is high: keep windows shut", "NOx is very high: keep windows shut"}}};
  return T[metric & 3][o][k];
}
// lvl = ring rating, dp / ah = indoor dew point (C) and absolute humidity (g/m3)
inline const char *line(int lvl, int metric, float dp, float ah, const Data &w) {
  if (lvl < 0) return "Readings in a minute";
  if (lvl >= 2) return advice(metric, lvl, w.aqi);
  { auto &mo = nudesk::mold();                       // v0.7.0
    if (mo.level() >= 1) { static char mb[56];
      snprintf(mb, sizeof(mb), mo.level() >= 2 ? "Mold risk: damp for %.0f h, dry the room" : "Mold watch: damp for %.0f h today", mo.hours());
      return mb; } }
  int m = std::isnan(dp) ? 0 : nudesk::score_dp(dp);
  if (m >= 2 && dp < 3) return m >= 3 ? "Air is very dry: run a humidifier" : "Air is dry: a humidifier helps";
  if (m >= 2) {
    float out = w.ok ? nudesk::abs_hum(w.t, w.rh) : NAN;
    if (out < ah - 1.0f && !(w.aqi > 100)) return m >= 3 ? "Air is very damp: open a window" : "Air is damp: open a window";
    return m >= 3 ? "Air is very damp: run a dehumidifier" : "Air is damp: a dehumidifier helps";
  }
  return lvl == 0 ? "Air quality" : "Air is fine";
}
}  // namespace nuwx
