// nu_pic.h (v0.12.0, slideshow v0.13.0) - photos behind the screensaver.
// With a memory card (nu_sd.h) the photos there take turns; without one the single photo in the settings storage shows.
// Reading and unpacking runs in the worker task of nu_sd.h, so the screen never waits; show() swaps the finished one in.
// The browser crops and shrinks it to 480 x 800 and sends a JPEG of at most 120 KB to POST /pic. It is kept in the
// settings storage (NVS), so it survives updates and a factory reset erases it. The picture is unpacked into PSRAM
// (750 KB) only while the screensaver shows. The text colour, the shade behind the text and the spot are worked out
// from the picture; web/index.html has the same rules for its preview (look(), area(), spot()).
#pragma once
#include <atomic>
#include <cmath>
#include <vector>
#include <lvgl.h>
#include "esp_heap_caps.h"
#include "esp_random.h"
#include "esp_rom_crc.h"
#include "esp32s3/rom/tjpgd.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "esphome/core/preferences.h"
#include "esphome/core/log.h"
#include "nu_desk.h"
#include "nu_sd.h"

namespace nupic {
static const int W = 480, H = 800, GW = 60, GH = 100;     // luminance grid: one cell per 8 x 8 pixels
static const size_t MAX_BYTES = 120 * 1024, MAX_CARD = 300 * 1024;     // settings storage, memory card
inline std::atomic<uint32_t> &id() { static std::atomic<uint32_t> i{0}; return i; }        // 0 = no picture
inline std::atomic<uint32_t> &bytes() { static std::atomic<uint32_t> b{0}; return b; }

// ---- JPEG, with the decoder in the chip's ROM (baseline JPEG only, which is what browsers write) ----
struct Job { const uint8_t *p; size_t n, i; uint16_t *out; };
inline UINT jin(JDEC *d, BYTE *buf, UINT n) {
  Job *j = (Job *) d->device;
  if (n > j->n - j->i) n = j->n - j->i;
  if (buf) memcpy(buf, j->p + j->i, n);
  j->i += n;
  return n;
}
inline UINT jout(JDEC *d, void *px, JRECT *r) {
  static const uint8_t BAYER[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};   // hides 16-bit colour steps
  Job *j = (Job *) d->device;
  const uint8_t *s = (const uint8_t *) px;
  if (r->right >= W || r->bottom >= H) return 0;
  if (j->out == nullptr) return 1;                         // only checking the file
  for (int y = r->top; y <= r->bottom; y++)
    for (int x = r->left; x <= r->right; x++, s += 3) {
      int b = BAYER[y & 3][x & 3];
      int R = std::min(255, s[0] + b / 2), G = std::min(255, s[1] + b / 4), B = std::min(255, s[2] + b / 2);
      j->out[y * W + x] = (uint16_t) ((R >> 3) << 11 | (G >> 2) << 5 | B >> 3);
    }
  return 1;
}
inline bool decode(const uint8_t *p, size_t n, uint16_t *out) {
  const size_t POOL = 4096;
  JDEC *d = (JDEC *) heap_caps_calloc(1, sizeof(JDEC), MALLOC_CAP_SPIRAM);
  void *pool = heap_caps_malloc(POOL, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  Job j{p, n, 0, out};
  JRESULT r = JDR_MEM1;
  if (d && pool) {
    r = jd_prepare(d, jin, pool, POOL, &j);
    if (r == JDR_OK) r = (d->width == (UINT) W && d->height == (UINT) H) ? jd_decomp(d, jout, 0) : JDR_PAR;
  }
  heap_caps_free(pool); heap_caps_free(d);
  if (r != JDR_OK) ESP_LOGW("pic", "picture not readable (%d)", (int) r);
  return r == JDR_OK;
}

// ---- storage ----
inline void begin() {
  nvs_handle_t h; size_t n = 0; uint32_t v = 0;
  if (nvs_open("nupic", NVS_READONLY, &h) != ESP_OK) return;
  if (nvs_get_u32(h, "id", &v) == ESP_OK && nvs_get_blob(h, "jpg", nullptr, &n) == ESP_OK && n > 0) { bytes() = n; id() = v; }
  nvs_close(h);
}
inline uint8_t *read(size_t &n) {                          // the caller frees it
  nvs_handle_t h; uint8_t *p = nullptr; n = 0;
  if (nvs_open("nupic", NVS_READONLY, &h) != ESP_OK) return nullptr;
  if (nvs_get_blob(h, "jpg", nullptr, &n) == ESP_OK && n > 0 && n <= MAX_BYTES) {
    p = (uint8_t *) heap_caps_malloc(n, MALLOC_CAP_SPIRAM);
    if (p && nvs_get_blob(h, "jpg", p, &n) != ESP_OK) { heap_caps_free(p); p = nullptr; }
  }
  nvs_close(h);
  return p;
}
inline esp_err_t save(const uint8_t *p, size_t n) {        // NVS writes the new one before it drops the old one
  nvs_handle_t h; esp_err_t e = nvs_open("nupic", NVS_READWRITE, &h);
  if (e != ESP_OK) return e;
  uint32_t v = esp_rom_crc32_le(0, p, n) | 1;
  e = nvs_set_blob(h, "jpg", p, n);
  if (e == ESP_OK) e = nvs_set_u32(h, "id", v);
  if (e == ESP_OK) e = nvs_commit(h);
  nvs_close(h);
  if (e == ESP_OK) { bytes() = n; id() = v; }
  return e;
}
inline void remove() {
  nvs_handle_t h;
  id() = 0; bytes() = 0;
  if (nvs_open("nupic", NVS_READWRITE, &h) != ESP_OK) return;
  nvs_erase_all(h); nvs_commit(h); nvs_close(h);
}

inline bool any() { return id() != 0 || nusd::count() > 0; }
// v0.19.0: factory reset that keeps the photo in the settings storage: it is written back after the erase.
// Photos on the card are not touched. The caller restarts the unit right after.
inline void reset_keep() {
  size_t n = 0; uint8_t *p = read(n);
  esphome::global_preferences->reset();
  if (p == nullptr) return;
  esp_err_t e = nvs_flash_init();
  if (e == ESP_OK) e = save(p, n);
  ESP_LOGI("pic", "photo kept over the reset: %s", esp_err_to_name(e));
  heap_caps_free(p);
}

// ---- upload, in the web server's task (one request at a time) ----
// to: -1 = the single photo in the settings storage, 0 = a new photo on the card, else replace that photo on the card
struct Up { uint8_t *p = nullptr; size_t n = 0, max = 0; int to = -1; bool big = false; int code = 400; std::string msg = "No picture received."; };
inline Up &up() { static Up u; return u; }
inline void upload(bool allowed, int to, size_t index, const uint8_t *data, size_t len, bool final) {
  Up &u = up();
  if (index == 0 && data == nullptr && !final) {
    heap_caps_free(u.p); u = Up();
    if (!allowed) { u.code = 403; u.msg = "Not from the unit's page."; return; }
    u.to = to; u.max = to < 0 ? MAX_BYTES : MAX_CARD;
    u.p = (uint8_t *) heap_caps_malloc(u.max, MALLOC_CAP_SPIRAM);
    if (!u.p) { u.code = 500; u.msg = "Not enough memory."; }
    return;
  }
  if (!u.p) return;
  if (!final) {
    if (u.n + len > u.max) { u.big = true; return; }
    memcpy(u.p + u.n, data, len); u.n += len;
    return;
  }
  if (u.big) { u.code = 413; u.msg = "The picture is too large."; }
  else if (!decode(u.p, u.n, nullptr)) { u.code = 415; u.msg = "The unit cannot read this picture."; }
  else if (u.to < 0) {
    esp_err_t e = save(u.p, u.n);
    u.code = e == ESP_OK ? 200 : 507; u.msg = e == ESP_OK ? "ok" : "Not enough storage on the unit.";
    ESP_LOGI("pic", "picture of %u bytes: %s, stack left %u", (unsigned) u.n, esp_err_to_name(e), (unsigned) uxTaskGetStackHighWaterMark(nullptr));
  } else {
    uint32_t id = u.to;
    esp_err_t e = nusd::save(id, u.p, u.n);
    u.code = e == ESP_OK ? 200 : 507;
    u.msg = e == ESP_OK ? "ok " + std::to_string(id) : e == ESP_ERR_NOT_FOUND ? "The memory card is not there." : e == ESP_ERR_NO_MEM ? "The memory card is full." : "The memory card could not be written.";
  }
  heap_caps_free(u.p); u.p = nullptr;
}

// ---- colours ----
inline float lin(float v) { return v <= 0.03928f ? v / 12.92f : powf((v + 0.055f) / 1.055f, 2.4f); }
inline float grey(float l) { return l <= 0.0031308f ? l * 12.92f : 1.055f * powf(l, 1 / 2.4f) - 0.055f; }
inline float lum(uint32_t c) {
  return 0.2126f * lin((c >> 16 & 255) / 255.0f) + 0.7152f * lin((c >> 8 & 255) / 255.0f) + 0.0722f * lin((c & 255) / 255.0f);
}
inline float contrast(float a, float b) { return (std::max(a, b) + 0.05f) / (std::min(a, b) + 0.05f); }
inline uint32_t mix(uint32_t c, uint32_t to, float k) {
  uint32_t o = 0;
  for (int s = 16; s >= 0; s -= 8) o |= (uint32_t) lroundf((c >> s & 255) * (1 - k) + (to >> s & 255) * k) << s;
  return o;
}
struct Frame {                                             // one unpacked photo
  uint32_t key = 0, accent = 0x3D8BFD;                     // key: 1..65535 = photo on the card, above = the single photo
  uint16_t *px = nullptr;
  float *g = nullptr;                                      // GW x GH relative luminance
  void drop() { heap_caps_free(px); heap_caps_free(g); *this = Frame(); }
};
struct Pic : Frame {
  uint32_t bad = 0;
  lv_image_dsc_t dsc{};
  lv_obj_t *img = nullptr;
};
inline Pic &pic() { static Pic p; return p; }
inline uint32_t single() { uint32_t v = id(); return v ? v | 0x10000 : 0; }
inline void measure(Frame &p) {                            // luminance grid and the picture's own colour
  static float L5[32], L6[64];
  if (L6[63] == 0) { for (int i = 0; i < 32; i++) L5[i] = lin(i / 31.0f); for (int i = 0; i < 64; i++) L6[i] = lin(i / 63.0f); }
  float w[24] = {0}, cr[24] = {0}, cg[24] = {0}, cb[24] = {0};
  for (int gy = 0; gy < GH; gy++) for (int gx = 0; gx < GW; gx++) {
    float l = 0;
    for (int k = 0; k < 4; k++) {
      uint16_t c = p.px[(gy * 8 + (k & 2 ? 6 : 2)) * W + gx * 8 + (k & 1 ? 6 : 2)];
      int r = c >> 11, g = c >> 5 & 63, b = c & 31;
      l += 0.2126f * L5[r] + 0.7152f * L6[g] + 0.0722f * L5[b];
      if (k) continue;
      float R = r / 31.0f, G = g / 63.0f, B = b / 31.0f, mx = std::max({R, G, B}), mn = std::min({R, G, B}), d = mx - mn;
      if (d < 0.08f) continue;
      float hue = mx == R ? (G - B) / d : mx == G ? 2 + (B - R) / d : 4 + (R - G) / d;
      if (hue < 0) hue += 6;
      int i = std::min(23, (int) (hue * 4)); float q = d * d;
      w[i] += q; cr[i] += R * q; cg[i] += G * q; cb[i] += B * q;
    }
    p.g[gy * GW + gx] = l / 4;
  }
  int best = 0; for (int i = 1; i < 24; i++) if (w[i] > w[best]) best = i;
  p.accent = w[best] < 1.0f ? 0x8B98A9 : (uint32_t) lroundf(cr[best] / w[best] * 255) << 16 | (uint32_t) lroundf(cg[best] / w[best] * 255) << 8 | (uint32_t) lroundf(cb[best] / w[best] * 255);
}
// ---- background loading: the main loop asks, the worker fills `next`, the main loop takes it ----
struct Next { std::atomic<int> st{0}; uint32_t key = 0; Frame f; };     // 0 free, 1 loading, 2 ready, 3 failed
inline Next &next() { static Next n; return n; }
inline void work() {                                       // in the worker task
  Next &x = next(); Frame &f = x.f;
  uint32_t t0 = millis(); size_t n = 0;
  uint8_t *j = x.key < 0x10000 ? nusd::read_now(x.key, n) : read(n);
  uint32_t t1 = millis();
  bool ok = false;
  if (j) {
    f.px = (uint16_t *) heap_caps_malloc(W * H * 2, MALLOC_CAP_SPIRAM);
    f.g = (float *) heap_caps_malloc(GW * GH * sizeof(float), MALLOC_CAP_SPIRAM);
    ok = f.px && f.g && decode(j, n, f.px);
    heap_caps_free(j);
  }
  if (ok) { measure(f); f.key = x.key; ESP_LOGI("pic", "photo %u: read %u ms, unpacked %u ms, colour %06X", (unsigned) x.key, (unsigned) (t1 - t0), (unsigned) (millis() - t1), (unsigned) f.accent); }
  else { f.drop(); ESP_LOGW("pic", "photo %u could not be loaded", (unsigned) x.key); }
  x.st = ok ? 2 : 3;
}
inline bool ready() { return next().st >= 2; }
inline void unload() {                                     // the screensaver closed: give the memory back
  Pic &p = pic(); Next &x = next();
  if (x.st >= 2) { x.f.drop(); x.st = 0; }
  if (p.img) { lv_image_set_src(p.img, nullptr); lv_obj_set_hidden(p.img, true); }
  p.drop(); p.bad = 0;
}
inline bool loaded() { return pic().px != nullptr || ready(); }

// ---- slideshow: which photo is next. slide = pace (0 every minute, 1 = 5, 2 = 15, 3 = 60 minutes, 4 = each start) + 8 if shuffled
struct Show { uint32_t cur = 0, at = 0, gen = 0; std::vector<uint16_t> bag; int fails = 0; };
inline Show &slides() { static Show s; return s; }
inline uint32_t choose(int slide, bool start) {
  static const uint16_t PACE[] = {1, 5, 15, 60, 0};
  Show &s = slides();
  auto ids = nusd::list(s.gen == nusd::gen() ? nullptr : &s.gen, &s.bag);      // a changed card empties the bag
  if (ids.empty() || s.fails > 3) { s.cur = 0; if (start) s.fails = 0; return single(); }
  uint32_t mins = PACE[std::min(4, slide & 7)];
  bool gone = !std::binary_search(ids.begin(), ids.end(), (uint16_t) s.cur);
  bool due = start || gone || s.cur == pic().bad || (mins && millis() - s.at > mins * 60000UL);
  if (!due) return s.cur;
  if (s.cur == pic().bad && s.cur) s.fails++; else if (!start) s.fails = 0;
  if (slide & 8) {                                         // shuffled: every photo once before any comes again
    if (s.bag.empty()) {
      s.bag = ids;
      for (size_t i = s.bag.size() - 1; i > 0; i--) std::swap(s.bag[i], s.bag[esp_random() % (i + 1)]);
      if (s.bag.size() > 1 && s.bag.back() == s.cur) std::swap(s.bag.back(), s.bag.front());
    }
    s.cur = s.bag.back(); s.bag.pop_back();
  } else {
    auto it = std::upper_bound(ids.begin(), ids.end(), (uint16_t) s.cur);
    s.cur = it == ids.end() ? ids.front() : *it;
  }
  s.at = millis();
  return s.cur;
}
// main loop: returns true when another photo was just put on the page
inline bool show(lv_obj_t *page, uint32_t want) {
  Pic &p = pic(); Next &x = next(); bool swapped = false;
  if (x.st == 3) { p.bad = x.key; x.st = 0; }
  if (x.st == 2) {
    if (x.key == want) {
      if (p.img) lv_image_set_src(p.img, nullptr);
      p.drop(); static_cast<Frame &>(p) = x.f; x.f = Frame(); p.bad = 0;
      p.dsc = lv_image_dsc_t{};
      p.dsc.header.magic = LV_IMAGE_HEADER_MAGIC; p.dsc.header.cf = LV_COLOR_FORMAT_RGB565;
      p.dsc.header.w = W; p.dsc.header.h = H; p.dsc.header.stride = W * 2;
      p.dsc.data_size = W * H * 2; p.dsc.data = (const uint8_t *) p.px;
      if (!p.img) { p.img = lv_image_create(page); lv_obj_set_pos(p.img, 0, 0); lv_obj_remove_flag(p.img, LV_OBJ_FLAG_CLICKABLE); lv_obj_move_to_index(p.img, 0); }
      lv_image_set_src(p.img, &p.dsc); lv_obj_set_hidden(p.img, false); lv_obj_invalidate(p.img);
      swapped = true;
    } else x.f.drop();
    x.st = 0;
  }
  if (want == 0) { if (p.px) { unload(); swapped = true; } return swapped; }
  if (p.key != want && p.bad != want && x.st == 0) { x.key = want; x.st = 1; if (!nusd::post(work)) x.st = 0; }
  return swapped;
}

// brightness of the picture under a box: dark end (p10), bright end (p90) and how busy it is
struct Area { float lo = 0, hi = 0, busy = 0; };
inline Area area(int x, int y, int w, int h) {
  Area a; Pic &p = pic();
  if (!p.g) return a;
  uint16_t hist[64] = {0}; int n = 0; float s = 0, s2 = 0;
  for (int gy = std::max(0, y / 8); gy <= std::min(GH - 1, (y + h - 1) / 8); gy++)
    for (int gx = std::max(0, x / 8); gx <= std::min(GW - 1, (x + w - 1) / 8); gx++) {
      float v = grey(p.g[gy * GW + gx]); n++; s += v; s2 += v * v;
      hist[std::min(63, (int) (v * 64))]++;
    }
  if (!n) return a;
  int c = 0, lo = -1, hi = 63;
  for (int i = 0; i < 64; i++) { c += hist[i]; if (lo < 0 && c * 10 > n) lo = i; if (c * 10 >= n * 9) { hi = i; break; } }
  a.lo = lo / 64.0f; a.hi = (hi + 1) / 64.0f;
  a.busy = sqrtf(std::max(0.0f, s2 / n - s / n * (s / n)));
  return a;
}
// a calm spot: the best four of sixteen tries, then one of those, so it still moves around
inline void spot(int w, int h, int edge, int &x, int &y) {
  int rx = std::max(1, W - w - 2 * edge), ry = std::max(1, H - h - 2 * edge);
  struct T { int x, y; float b; } t[16];
  bool have = pic().g != nullptr;
  for (auto &q : t) {
    q.x = edge + esp_random() % rx; q.y = edge + esp_random() % ry;
    q.b = 0; if (have) { Area a = area(q.x, q.y, w, h); q.b = a.busy + (a.hi - a.lo) * 0.3f; }
  }
  if (have) std::sort(t, t + 16, [](const T &a, const T &b) { return a.b < b.b; });
  const T &q = t[have ? esp_random() % 4 : 0]; x = q.x; y = q.y;
}
// text mode: 0 automatic, 1 light, 2 dark, 3 from the picture
struct Look { uint32_t text = 0xC9D1D9; bool dark = false; int shade = 0; };   // shade = percent of black (white under dark text)
inline uint32_t on(uint32_t c, bool dark) { return nudesk::swap_col(c, dark); }   // the partner that reads on light
inline Look look(const Area &a, int mode, const uint32_t *extra, int n_extra) {
  Look best; if (pic().px == nullptr) return best;
  int best_s = 1000;
  for (int d = 0; d < 2; d++) {
    if ((mode == 1 && d) || (mode == 2 && !d)) continue;
    uint32_t t = d ? 0x10151C : 0xFFFFFF;
    if (mode == 3) { t = pic().accent; for (int i = 0; i < 20 && (d ? lum(t) > 0.05f : lum(t) < 0.55f); i++) t = mix(t, d ? 0x000000 : 0xFFFFFF, 0.12f); }
    float bg = d ? a.lo : a.hi, lt = lum(t); int s = 0;
    for (; s < 85; s += 5) {                               // the least shade that keeps every colour readable
      float b = lin(bg * (1 - s / 100.0f) + (d ? s / 100.0f : 0));
      bool ok = contrast(lt, b) >= 4.5f;
      for (int i = 0; ok && i < n_extra; i++) ok = contrast(lum(on(extra[i], d)), b) >= 3.0f;
      if (ok) break;
    }
    if (s < best_s) { best_s = s; best.text = t; best.dark = d; best.shade = s; }
  }
  return best;
}
// one colour per kind of weather (WMO code), from the unit's own palette so each has a partner for light backgrounds
inline uint32_t wx_col(int c, bool day) {
  if (c < 0) return 0x8B98A9;
  if (c <= 1) return day ? 0xF0C060 : 0x90B8D8;
  if (c >= 95) return 0xC084FC;
  if ((c >= 71 && c <= 77) || c == 85 || c == 86) return 0x74B9E8;
  if (c >= 51) return 0x5AA6E8;
  return 0xB8C2CF;                                         // clouds and fog
}
}  // namespace nupic
