// Nu-AQI Desk: own browser page (replaces ESPHome's web_server entity list)
//   GET  /         the page (nu_web_page.h)
//   GET  /state    live readings + settings, JSON (built in the main loop every 2 s)
//   GET  /history  24 h of 15-min averages per metric, JSON (built every minute)
//   GET  /firmware the update page; it sends the file to ESPHome's own POST /update
//   While the setup hotspot is open every other GET gets the Wi-Fi set-up page (web/setup.html).
//   POST /set?k=<key>&v=<value>   change a setting; applied in the main loop
// The web server runs in its own task, so it never touches entities or LVGL: it only copies
// strings built by the main loop, and queues setting changes for the main loop to apply.
#pragma once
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
#include "nvs.h"

namespace nuweb {
using namespace esphome;
using esphome::web_server_idf::AsyncWebHandler;
using esphome::web_server_idf::AsyncWebServerRequest;

struct Shared {
  std::mutex mu;
  std::string state = "{}";
  std::string hist = "{}";
  std::string scale = "[]";                             // recommended ranges, set once
  std::string version;                                  // set once at boot
  std::atomic<int> join{0};                             // Wi-Fi set-up: 0 nothing sent, 1 joining, 2 failed, 3 connected
  std::atomic<uint32_t> join_at{0};
  const uint8_t *fb = nullptr; size_t fb_len = 0;       // the screen's frame buffer, for GET /shot
  std::deque<std::pair<std::string, std::string>> q;   // pending setting changes
};
inline Shared &sh() { static Shared s; return s; }

// swap, not copy: both strings keep their memory, so the steady state allocates nothing
inline void set_state(std::string &s) { std::lock_guard<std::mutex> l(sh().mu); sh().state.swap(s); }
inline void set_hist(std::string &s) { std::lock_guard<std::mutex> l(sh().mu); sh().hist.swap(s); }
inline bool pop(std::string &k, std::string &v) {
  std::lock_guard<std::mutex> l(sh().mu);
  if (sh().q.empty()) return false;
  k = std::move(sh().q.front().first); v = std::move(sh().q.front().second); sh().q.pop_front();
  return true;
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
    return u == "/" || u == "/state" || u == "/history" || u == "/set" || u == "/scale" || u == "/shot" ||
           u == "/firmware" || u == "/fw-version" || u == "/setup" || u == "/setup-state";
  }
  void handleRequest(AsyncWebServerRequest *req) override {
    std::array<char, AsyncWebServerRequest::URL_BUF_SIZE> b;
    StringRef u = req->url_to(b);
    if (u == "/firmware") { page_(req, FIRMWARE, sizeof(FIRMWARE) - 1); return; }
    if (u == "/fw-version") { req->send(200, "text/plain", sh().version.c_str()); return; }
    if (u == "/setup-state") {
      char j[16]; snprintf(j, sizeof(j), "{\"st\":%d}", sh().join.load());
      req->send(200, "application/json", j); return;
    }
    if (u == "/setup") { page_(req, SETUP, sizeof(SETUP) - 1); return; }      // to look at it without the hotspot
#ifdef USE_CAPTIVE_PORTAL
    auto *cp = captive_portal::global_captive_portal;
    if (cp != nullptr && cp->is_active()) {
      if (u == "/config.json") { cp->handle_config(req); return; }
      if (u == "/wifisave") { sh().join_at = millis(); sh().join = 1; cp->handle_wifisave(req); return; }
      page_(req, SETUP, sizeof(SETUP) - 1);    // also the address phones ask for to find a set-up page, so it opens by itself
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
    if (u == "/shot") {                   // what the screen shows now: 800 x 480, RGB565, as the panel is mounted
      if (sh().fb == nullptr) { req->send(404, "text/plain", "no frame buffer"); return; }
      auto *r = req->beginResponse(200, "application/octet-stream", sh().fb, sh().fb_len);
      r->addHeader("Cache-Control", "no-store");
      req->send(r);
      return;
    }
    std::string body;
    { std::lock_guard<std::mutex> l(sh().mu); body = (u == "/state") ? sh().state : (u == "/scale") ? sh().scale : sh().hist; }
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
}  // namespace nuweb
