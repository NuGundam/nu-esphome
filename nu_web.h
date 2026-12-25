// Nu-AQI Desk: own browser page (replaces ESPHome's web_server entity list)
//   GET  /         the page (nu_web_page.h)
//   GET  /state    live readings + settings, JSON (built in the main loop every 2 s)
//   GET  /history  24 h of 15-min averages per metric, JSON (built every minute)
//   GET  /firmware the update page; it sends the file to ESPHome's own POST /update
//   While the setup hotspot is open every other GET gets the Wi-Fi set-up page (web/setup.html).
//   GET  /device   hardware and network details for expert mode, JSON [[name, value], ...] (every 10 s)
//   GET  /pic      the screensaver picture (JPEG); POST /pic sends a new one (multipart, see nu_pic.h)
//            ?f=<n> = photo n on the memory card, POST ?f=new adds one there
//   GET  /pics     the memory card and its photo numbers, JSON; POST /pics?del=<n|all> removes them
//   POST /set?k=<key>&v=<value>   change a setting; applied in the main loop
// The web server runs in its own task, so it never touches entities or LVGL: it only copies
// strings built by the main loop, and queues setting changes for the main loop to apply.
#pragma once
#include <esp_wifi.h>
#include <array>
#include <atomic>
#include <deque>
#include <mutex>
#include <string>
#include "esphome/components/web_server_base/web_server_base.h"
#ifdef USE_CAPTIVE_PORTAL
#include "esphome/components/captive_portal/captive_portal.h"
#endif
#include "nu_web_page.h"
#include "nu_pic.h"
#include "nvs.h"
#include "esphome/core/preferences.h"
#include "esp_chip_info.h"
#include "esp_flash.h"
#include "esp_psram.h"
#include "esp_system.h"
#include "esphome/components/sen6x/sen6x.h"

namespace nuweb {
using namespace esphome;
using esphome::web_server_idf::AsyncWebHandler;
using esphome::web_server_idf::AsyncWebServerRequest;

// v0.18.0: every unit has its own names, from the end of its MAC address
inline std::string mac_tail() {                         // "B2C3"
  uint8_t m[6]; get_mac_address_raw(m); char b[8]; snprintf(b, sizeof(b), "%02X%02X", m[4], m[5]); return b;
}
inline const std::string &setup_ssid(const char *base = nullptr) {      // "Nu-AQI-Setup-B2C3"; the base is given once at start
  static std::string s; if (base != nullptr) s = std::string(base) + "-" + mac_tail(); return s;
}

inline std::string &setup_url() { static std::string s = "http://192.168.4.1/"; return s; }      // the unit on its own hotspot; set once at start

struct Shared {
  std::mutex mu;
  std::string state = "{}";
  std::string hist = "{}";
  std::string dev = "[]";
  std::string scale = "[]";                             // recommended ranges, set once
  std::string version;                                  // set once at boot
  std::atomic<int> join{0};                             // Wi-Fi set-up: 0 nothing sent, 1 joining, 2 failed, 3 connected
  std::atomic<uint32_t> join_at{0};
  std::string ip;                                       // address on the home network, under mu
  std::atomic<uint32_t> used{0};                        // v0.15.1: last request, for Wi-Fi power saving
  const uint8_t *fb = nullptr; size_t fb_len = 0;       // the screen's frame buffer, for GET /shot
  std::deque<std::pair<std::string, std::string>> q;   // pending setting changes
};
inline Shared &sh() { static Shared s; return s; }

// swap, not copy: both strings keep their memory, so the steady state allocates nothing
inline void set_state(std::string &s) { std::lock_guard<std::mutex> l(sh().mu); sh().state.swap(s); }
inline void set_hist(std::string &s) { std::lock_guard<std::mutex> l(sh().mu); sh().hist.swap(s); }
inline void set_dev(std::string &s) { std::lock_guard<std::mutex> l(sh().mu); sh().dev.swap(s); }
inline bool pop(std::string &k, std::string &v) {
  std::lock_guard<std::mutex> l(sh().mu);
  if (sh().q.empty()) return false;
  k = std::move(sh().q.front().first); v = std::move(sh().q.front().second); sh().q.pop_front();
  return true;
}

// v0.15.1: power saving makes the page wait for the router's next beacon; off while somebody uses the page (main loop, every 2 s)
inline void wifi_speed() {
  uint32_t u = sh().used; wifi_ps_type_t want = u && millis() - u < 60000UL ? WIFI_PS_NONE : WIFI_PS_MIN_MODEM, is;
  if (esp_wifi_get_ps(&is) == ESP_OK && is != want) esp_wifi_set_ps(want);
}

class Handler : public AsyncWebHandler {
 public:
  bool canHandle(AsyncWebServerRequest *req) const override {
#ifdef USE_CAPTIVE_PORTAL
    if (captive_portal::global_captive_portal != nullptr && captive_portal::global_captive_portal->is_active())
      return req->method() == HTTP_GET;   // set-up hotspot: we are ahead of ESPHome's portal in the handler list
#endif
    std::array<char, AsyncWebServerRequest::URL_BUF_SIZE> b;
    StringRef u = req->url_to(b);
    return u == "/" || u == "/state" || u == "/history" || u == "/set" || u == "/scale" || u == "/shot" || u == "/device" ||
           u == "/pic" || u == "/pics" || u == "/firmware" || u == "/fw-version" || u == "/setup" || u == "/setup-state";
  }
  void handleUpload(AsyncWebServerRequest *req, const std::string &, size_t index, uint8_t *data, size_t len, bool final) override {
    std::array<char, AsyncWebServerRequest::URL_BUF_SIZE> b;
    if (req->url_to(b) != "/pic") return;
    int to = -1;
    if (index == 0 && data == nullptr && !final) { std::string f = req->arg("f"); to = f.empty() ? -1 : std::max(0, atoi(f.c_str())); }
    nupic::upload(req->hasHeader("X-Nu"), to, index, data, len, final);
  }
  void handleRequest(AsyncWebServerRequest *req) override {
    sh().used = millis() | 1;
    std::array<char, AsyncWebServerRequest::URL_BUF_SIZE> b;
    StringRef u = req->url_to(b);
    if (u == "/firmware") { page_(req, FIRMWARE, sizeof(FIRMWARE) - 1); return; }
    if (u == "/fw-version") { req->send(200, "text/plain", sh().version.c_str()); return; }
    if (u == "/setup-state") {
      std::string ip; { std::lock_guard<std::mutex> l(sh().mu); ip = sh().ip; }
      char j[160]; snprintf(j, sizeof(j), "{\"st\":%d,\"hn\":\"%s\",\"ip\":\"%s\"}", sh().join.load(), App.get_name().c_str(), ip.c_str());
      auto *r = req->beginResponse(200, "application/json", std::string(j));
      r->addHeader("Cache-Control", "no-store");
      r->addHeader("Access-Control-Allow-Origin", "*");      // the set-up page asks again from the home network
      req->send(r); return;
    }
    if (u == "/setup") { page_(req, SETUP, sizeof(SETUP) - 1); return; }      // to look at it without the hotspot
#ifdef USE_CAPTIVE_PORTAL
    auto *cp = captive_portal::global_captive_portal;
    if (cp != nullptr && cp->is_active()) {
      if (u == "/config.json") { cp->handle_config(req); return; }
      if (u == "/wifisave") { sh().join_at = millis(); sh().join = 1; cp->handle_wifisave(req); return; }
      if (u == "/") { page_(req, SETUP, sizeof(SETUP) - 1); return; }
      if (u == "/favicon.ico") { req->send(404, "text/plain", ""); return; }
      req->redirect(setup_url());              // the addresses phones ask for to test a network: a redirect makes them offer to sign in
      return;
    }
#endif
    if (u == "/") {
      auto *r = req->beginResponse(200, "text/html", (const uint8_t *) PAGE, sizeof(PAGE) - 1);
      r->addHeader("Cache-Control", "no-cache");
      req->send(r);
      return;
    }
    if (u == "/set") {
      if (req->method() != HTTP_POST) { req->send(405, "text/plain", "POST only"); return; }
      std::string k = req->arg("k"), v = req->arg("v");
      if (k.empty() || k.size() > 16 || v.size() > 80) { req->send(400, "text/plain", "bad setting"); return; }
      // resets only from our own page: another website cannot send this header without permission
      if ((k == "reset" || k == "cal") && !req->hasHeader("X-Nu")) { req->send(403, "text/plain", "not from the unit's page"); return; }
      { std::lock_guard<std::mutex> l(sh().mu); if (sh().q.size() < 16) sh().q.emplace_back(k, v); }
      req->send(200, "text/plain", "ok");
      return;
    }
    if (u == "/pic") {
      if (req->method() == HTTP_POST) {
        int c = nupic::up().code; std::string m = nupic::up().msg;
        nupic::up() = nupic::Up();
        req->send(c, "text/plain", m.c_str()); return;
      }
      size_t n = 0; std::string f = req->arg("f"); uint8_t *p = f.empty() ? nupic::read(n) : nusd::read(atoi(f.c_str()), n);
      if (p == nullptr) { req->send(404, "text/plain", "no picture"); return; }
      auto *r = req->beginResponse(200, "image/jpeg", p, n);
      r->addHeader("Cache-Control", "no-store");
      req->send(r);                       // sent before it returns
      heap_caps_free(p);
      return;
    }
    if (u == "/pics") {
      if (req->method() == HTTP_POST) {
        std::string d = req->arg("del");
        if (!req->hasHeader("X-Nu")) { req->send(403, "text/plain", "Not from the unit's page."); return; }
        if (d != "all" && atoi(d.c_str()) < 1) { req->send(400, "text/plain", "Which photo?"); return; }
        esp_err_t e = nusd::remove(d == "all" ? 0 : atoi(d.c_str()));
        req->send(e == ESP_OK ? 200 : 500, "text/plain", e == ESP_OK ? "ok" : "The memory card could not be changed."); return;
      }
      nusd::probe();                      // a card may have been put in
      auto *r = req->beginResponse(200, "application/json", nusd::json());
      r->addHeader("Cache-Control", "no-store");
      req->send(r);
      return;
    }
    if (u == "/shot") {                   // what the screen shows now: 800 x 480, RGB565, as the panel is mounted
      if (sh().fb == nullptr) { req->send(404, "text/plain", "no frame buffer"); return; }
      auto *r = req->beginResponse(200, "application/octet-stream", sh().fb, sh().fb_len);
      r->addHeader("Cache-Control", "no-store");
      req->send(r);
      return;
    }
    std::string body;
    { std::lock_guard<std::mutex> l(sh().mu); body = (u == "/state") ? sh().state : (u == "/scale") ? sh().scale : (u == "/device") ? sh().dev : sh().hist; }
    auto *r = req->beginResponse(200, "application/json", body);
    r->addHeader("Cache-Control", "no-store");
    req->send(r);
  }

 private:
  static void page_(AsyncWebServerRequest *req, const char *p, size_t n) {
    auto *r = req->beginResponse(200, "text/html", (const uint8_t *) p, n);
    r->addHeader("Cache-Control", "no-store");
    req->send(r);
  }
};

inline void begin() {
  auto *base = web_server_base::global_web_server_base;
  base->add_handler(new Handler());   // NOLINT: lives forever
  base->init();                       // keep the listener up after the setup hotspot closes
}

// small JSON helpers for the main loop
inline void jnum(std::string &s, float x, int dp) {
  if (std::isnan(x)) { s += "null"; return; }
  char b[24]; snprintf(b, sizeof(b), "%.*f", dp, x); s += b;
}
inline void jstr(std::string &s, const std::string &x) {
  s += '"';
  for (char c : x) { if (c == '"' || c == '\\') s += '\\'; if ((unsigned char) c >= 0x20) s += c; }
  s += '"';
}

// ---- the name the owner gives the unit, on the web page only (v0.18.0; main loop) ----
struct Nick { char n[49]; };
inline Nick &nick() { static Nick x{}; return x; }
inline ESPPreferenceObject nick_pref() { return global_preferences->make_preference<Nick>(0x4E754E4D, true); }
inline void load_nick() { auto p = nick_pref(); Nick x{}; if (p.load(&x)) { x.n[48] = 0; nick() = x; } }
inline void set_nick(const std::string &v) {
  std::string t; for (char c : v) if ((unsigned char) c >= 0x20 && c != 0x7F) t += c;
  size_t a = t.find_first_not_of(' '); t = a == std::string::npos ? "" : t.substr(a);
  if (t.size() > 48) { size_t e = 48; while (e > 0 && ((unsigned char) t[e] & 0xC0) == 0x80) e--; t.resize(e); }     // not in the middle of a letter
  while (!t.empty() && t.back() == ' ') t.pop_back();
  Nick x{}; memcpy(x.n, t.data(), t.size());
  if (strcmp(x.n, nick().n) == 0) return;
  nick() = x; auto p = nick_pref(); if (p.save(&x)) global_preferences->sync();
}

// ---- device info (v0.10.0) ----
inline const char *wifi_word(float rssi) {              // same steps as sig() in web/index.html
  return std::isnan(rssi) ? "no" : rssi >= -55 ? "excellent" : rssi >= -67 ? "good" : rssi >= -75 ? "fair" : "weak";
}
// ESPHome reads the sensor's serial number and firmware at start but only logs them. The class is final and
// the fields are protected; naming a member in an explicit template instantiation is allowed.
using Sen = sen6x::SEN6XComponent;
char (&sen_serial(Sen &))[33];
uint8_t &sen_major(Sen &);
uint8_t &sen_minor(Sen &);
template<char (Sen::*P)[33]> struct SenSerial { friend char (&sen_serial(Sen &s))[33] { return s.*P; } };
template<uint8_t Sen::*P> struct SenMajor { friend uint8_t &sen_major(Sen &s) { return s.*P; } };
template<uint8_t Sen::*P> struct SenMinor { friend uint8_t &sen_minor(Sen &s) { return s.*P; } };
template struct SenSerial<&Sen::serial_number_>;
template struct SenMajor<&Sen::firmware_version_major_>;
template struct SenMinor<&Sen::firmware_version_minor_>;

inline std::string chip_text() {
  esp_chip_info_t c; esp_chip_info(&c);
  char b[64]; snprintf(b, sizeof(b), "ESP32-S3 rev %d.%d, %d cores, %u MHz", c.revision / 100, c.revision % 100, c.cores,
                       (unsigned) (arch_get_cpu_freq_hz() / 1000000));
  return b;
}
inline std::string memory_text() {
  uint32_t f = 0; esp_flash_get_size(nullptr, &f);
  char b[48]; snprintf(b, sizeof(b), "%u MB flash, %u MB PSRAM", (unsigned) (f >> 20), (unsigned) (esp_psram_get_size() >> 20));
  return b;
}
// With code and constants in PSRAM an ESP32-S3 can report a normal restart as a watchdog reset (ESPHome's debug
// component notes the same). So a planned restart leaves a mark, which the next start reads and clears.
inline bool &planned() { static bool p = false; return p; }
inline ESPPreferenceObject restart_mark() { return global_preferences->make_preference<uint32_t>(0x4E755273); }
inline void note_restart() { auto p = restart_mark(); uint32_t v = 1; if (p.save(&v)) global_preferences->sync(); }
inline void read_restart() {
  auto p = restart_mark(); uint32_t v = 0;
  planned() = p.load(&v) && v == 1;
  if (planned()) { v = 0; if (p.save(&v)) global_preferences->sync(); }
}
inline const char *restart_text() {
  if (planned() && (esp_reset_reason() == ESP_RST_WDT || esp_reset_reason() == ESP_RST_SW)) return "Normal restart or update";
  switch (esp_reset_reason()) {
    case ESP_RST_POWERON: return "Power switched on";
    case ESP_RST_SW: return "Normal restart or update";
    case ESP_RST_BROWNOUT: return "Supply voltage too low";
    case ESP_RST_PANIC: return "Software fault";
    case ESP_RST_INT_WDT: case ESP_RST_TASK_WDT: case ESP_RST_WDT: return "Watchdog (it stopped responding)";
    case ESP_RST_EXT: case ESP_RST_USB: return "Reset button or USB";
    default: return "Unknown";
  }
}
}  // namespace nuweb
