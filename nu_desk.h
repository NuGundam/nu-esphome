// nu_desk.h  v0.1 (2026-12-13) - helpers for the Nu-AQI Desk unit (CrowPanel Advance 5" + SEN66).
// Level rules are the NU-AQI-3 ones (nu-aqi-3.yaml v5.13): each pollutant scores 0..4, the worst wins.
#pragma once
#include <cmath>
#include <cstdio>
#include <cstring>
#include <algorithm>
#include <string>
#include "esp_heap_caps.h"
#include "esphome/core/time.h"
#include <lvgl.h>
#include <cstring>
#include "esp_random.h"

namespace nudesk {

// metric index
enum { M_CO2 = 0, M_PM = 1, M_VOC = 2, M_NOX = 3, M_TEMP = 4, M_HUM = 5, M_AH = 6, M_DP = 7, M_N = 8, M_AQ = 8, M_ALL = 9 };

static const char *const LEVEL_NAME[] = {"Excellent", "Good", "Moderate",
                                         "Unhealthy for Sensitive Groups", "Unhealthy", "Very Unhealthy"};
static const char *const LEVEL_SHORT[] = {"Excellent", "Good", "Moderate", "Sensitive", "Unhealthy", "Very Unhealthy"};
static const uint32_t LEVEL_COL[] = {0x2ECC71, 0x9BD13A, 0xF4C430, 0xF39C12, 0xE74C3C, 0x9B59B6};
static const uint32_t WARM_COL = 0x3D8BFD;   // warming up / no data
static const uint32_t COMFORT_COL = 0x5DADE2; // temperature and humidity tiles (no health level)

inline int score_co2(float c) { return (c <= 600) ? 0 : (c <= 1000) ? 1 : (c <= 1500) ? 2 : (c <= 2000) ? 3 : 4; }
inline int score_voc(float v) { return (v <= 150) ? 0 : (v <= 250) ? 1 : (v <= 350) ? 2 : (v <= 450) ? 3 : 4; }
inline int score_nox(float n) { return (n <= 50) ? 0 : (n <= 100) ? 1 : (n <= 200) ? 2 : (n <= 300) ? 3 : 4; }
inline int score_pm(float a) { return (a <= 50) ? 0 : (a <= 100) ? 1 : (a <= 150) ? 2 : (a <= 200) ? 3 : 4; }

// -1 = still warming up (same test as NU-AQI-3)
inline int combined(float co2, float voc, float nox, float pm_aqi) {
  if (std::isnan(voc) || voc <= 0 || std::isnan(co2) || co2 <= 0 || std::isnan(pm_aqi)) return -1;
  int ns = std::isnan(nox) ? 0 : score_nox(nox);
  return std::max({score_co2(co2), score_voc(voc), ns, score_pm(pm_aqi)});
}

// ---- moisture (v0.5.0). Dew point and absolute humidity (AH) say how much water is really in the air.
// Unlike relative humidity they do not shift when the unit warms its own sensor.
inline float dew_point(float t, float rh) {            // C, Magnus
  if (std::isnan(t) || std::isnan(rh) || rh <= 0) return NAN;
  float g = logf(rh / 100.0f) + 17.62f * t / (243.12f + t);
  return 243.12f * g / (17.62f - g);
}
inline float abs_hum(float t, float rh) {              // g/m3
  if (std::isnan(t) || std::isnan(rh) || rh <= 0) return NAN;
  return 216.7f * (rh / 100.0f * 6.112f * expf(17.62f * t / (243.12f + t))) / (273.15f + t);
}
// 0 comfortable .. 4 far off; comfort only, the ring's air-quality rating does not use it
// ---- recommended indoor ranges (v0.6.0): one table for tile colours, the scale bars and the browser page.
// n edges split lo..hi into n+1 bands; l[] is each band's colour level (0 = recommended). Temperatures in C.
struct Scale { float lo, hi; int n; float e[7]; int8_t l[8]; };
static const Scale SCALE[M_ALL] = {
  {400, 2500, 4, {600, 1000, 1500, 2000}, {0, 1, 2, 3, 4}},                       // CO2 ppm
  {0, 150, 4, {9.0f, 35.4f, 55.4f, 125.4f}, {0, 1, 2, 3, 4}},                     // PM2.5 ug/m3 (EPA 2024 AQI steps)
  {0, 500, 4, {150, 250, 350, 450}, {0, 1, 2, 3, 4}},                             // VOC index
  {0, 350, 4, {50, 100, 200, 300}, {0, 1, 2, 3, 4}},                              // NOx index
  {14, 32, 6, {16, 18, 20, 25, 27, 29}, {3, 2, 1, 0, 1, 2, 3}},                   // temperature C
  {10, 80, 6, {20, 25, 30, 50, 60, 70}, {3, 2, 1, 0, 1, 2, 3}},                   // relative humidity %
  {2, 20, 7, {3.6f, 4.8f, 5.9f, 11.3f, 13.6f, 15.8f, 18.3f}, {3, 2, 1, 0, 1, 2, 3, 4}},   // absolute humidity g/m3
  {-8, 24, 7, {-4, 0, 3, 13, 16, 18.5f, 21}, {3, 2, 1, 0, 1, 2, 3, 4}},           // dew point C
  {0, 100, 4, {20, 40, 60, 80}, {4, 3, 2, 1, 0}},                                 // air score (v0.7.0), 100 = clean
};
inline int scale_band(int m, float x) { const Scale &s = SCALE[m]; int i = 0; while (i < s.n && x > s.e[i]) i++; return i; }
inline int scale_level(int m, float x) { return SCALE[m].l[scale_band(m, x)]; }
inline int score_dp(float d) { return scale_level(M_DP, d); }
inline int score_ah(float a) { return scale_level(M_AH, a); }
// words for the comfort readings (temperature, humidity, absolute humidity, dew point)
inline const char *comfort_name(int m, float x) {
  const Scale &s = SCALE[m]; int b = scale_band(m, x), g = 0;
  while (g < s.n && s.l[g] != 0) g++;
  int l = s.l[b] > 3 ? 3 : s.l[b];
  if (l == 0) return "Comfortable";
  static const char *const W[4][3] = {{"A little cool", "Cool", "Cold"}, {"A little warm", "Warm", "Hot"},
                                      {"A little dry", "Dry", "Very dry"}, {"A little damp", "Damp", "Very damp"}};
  return W[(m == M_TEMP ? 0 : 2) + (b > g ? 1 : 0)][l - 1];
}

// which pollutant decides the level (for the line under the ring)
inline int driver(float co2, float voc, float nox, float pm_aqi) {
  int s[4] = {score_co2(co2), score_pm(pm_aqi), score_voc(voc), std::isnan(nox) ? 0 : score_nox(nox)};
  int best = 0;
  for (int i = 1; i < 4; i++) if (s[i] > s[best]) best = i;
  return best;   // M_CO2, M_PM, M_VOC, M_NOX
}

// EPA AQI from PM2.5 / PM10 concentrations (May-2024 breakpoints), the max of the two
inline float epa_pm_aqi(float c25, float c10) {
  if (std::isnan(c25) || std::isnan(c10)) return NAN;
  c25 = floorf(c25 * 10.0f) / 10.0f;
  c10 = floorf(c10);
  struct BP { float lo, hi; int alo, ahi; };
  static const BP b25[] = {{0, 9.0f, 0, 50}, {9.1f, 35.4f, 51, 100}, {35.5f, 55.4f, 101, 150},
                           {55.5f, 125.4f, 151, 200}, {125.5f, 225.4f, 201, 300}, {225.5f, 325.4f, 301, 500}};
  static const BP b10[] = {{0, 54, 0, 50}, {55, 154, 51, 100}, {155, 254, 101, 150},
                           {255, 354, 151, 200}, {355, 424, 201, 300}, {425, 604, 301, 500}};
  auto calc = [](float c, const BP *t) -> int {
    if (c <= 0) return 0;
    for (int i = 0; i < 6; i++)
      if (c >= t[i].lo && c <= t[i].hi)
        return (int) roundf((t[i].ahi - t[i].alo) * (c - t[i].lo) / (t[i].hi - t[i].lo)) + t[i].alo;
    // between two bands (e.g. 9.05 before truncation) or above the table
    for (int i = 0; i < 5; i++) if (c > t[i].hi && c < t[i + 1].lo) return t[i + 1].alo;
    return 500;
  };
  return (float) std::max(calc(c25, b25), calc(c10, b10));
}

// ---- EPA NowCast (12 hourly means, newest first; hour 0 = the running partial hour) ----
struct NowCast {
  float sum25 = 0, sum10 = 0; int cnt = 0;
  float h25[12] = {0}, h10[12] = {0}; int hours = 0;
  float out25 = NAN, out10 = NAN;
  void add(float p25, float p10) {   // call once a minute
    if (std::isnan(p25) || std::isnan(p10)) return;
    sum25 += p25; sum10 += p10; cnt++;
    if (cnt >= 60) {
      for (int i = 11; i > 0; i--) { h25[i] = h25[i - 1]; h10[i] = h10[i - 1]; }
      h25[0] = sum25 / cnt; h10[0] = sum10 / cnt;
      if (hours < 12) hours++;
      sum25 = sum10 = 0; cnt = 0;
    }
    float a[13], b[13]; int n = 0;
    if (cnt > 0) { a[n] = sum25 / cnt; b[n] = sum10 / cnt; n++; }
    for (int i = 0; i < hours && n < 12; i++) { a[n] = h25[i]; b[n] = h10[i]; n++; }
    out25 = calc(a, n); out10 = calc(b, n);
  }
  static float calc(const float *c, int n) {
    if (n == 0) return NAN;
    if (n == 1) return c[0];
    float mn = c[0], mx = c[0];
    for (int i = 1; i < n; i++) { mn = std::min(mn, c[i]); mx = std::max(mx, c[i]); }
    float w = (mx > 0) ? 1.0f - (mx - mn) / mx : 1.0f;
    if (w < 0.5f) w = 0.5f;
    float num = 0, den = 0, wi = 1;
    for (int i = 0; i < n; i++) { num += wi * c[i]; den += wi; wi *= w; }
    return den > 0 ? num / den : NAN;
  }
};
inline NowCast &nowcast() { static NowCast n; return n; }

// ---- light / dark theme (v0.3.5): each dark colour has one light partner. The light ones are all
// different from each other (and never pure white, which the QR code uses) so the swap works both ways.
static const uint32_t THEME[][2] = {
  {0x0B0F17, 0xF1F4F8}, {0x05070C, 0xF1F4F9}, {0x141B26, 0xFFFFFE}, {0x0F1520, 0xFFFFFD},   // page, splash, card, graph
  {0x1B2433, 0xD9E0E9}, {0x2A3445, 0xC6CFDB}, {0x1E2735, 0xE3E8EF},                         // track, border, grid
  {0xE6EDF3, 0x17202B}, {0xB8C2CF, 0x3A4553}, {0x8B98A9, 0x566272}, {0x6B7789, 0x647080}, {0x3A4556, 0x7A8696},   // text
  {0x3D8BFD, 0x1F6FE0}, {0x5DADE2, 0x2478AD},                                               // accent, comfort
  {0x2ECC71, 0x178044}, {0x9BD13A, 0x557E0E}, {0xF4C430, 0x8F6800}, {0xF39C12, 0xB05A00}, {0xE74C3C, 0xCB3324}, {0x9B59B6, 0x7E3F98},
};
inline bool &theme_light() { static bool l = false; return l; }
inline uint32_t swap_col(uint32_t c, bool light) {
  for (auto &p : THEME) if (p[light ? 0 : 1] == c) return p[light ? 1 : 0];
  return c;
}
inline lv_color_t th(uint32_t dark) { return lv_color_hex(theme_light() ? swap_col(dark, true) : dark); }

// colours the yaml leaves to LVGL's own theme: name them once (dark) so the swap can find them
inline void theme_init(lv_obj_t *o) {
  if (lv_obj_check_type(o, &lv_button_class)) {
    lv_obj_set_style_bg_color(o, lv_color_hex(0x141B26), 0);
    lv_obj_set_style_text_color(o, lv_color_hex(0xE6EDF3), 0);
  } else if (lv_obj_check_type(o, &lv_dropdown_class)) {
    for (lv_obj_t *x : {o, lv_dropdown_get_list(o)}) {
      lv_obj_set_style_bg_color(x, lv_color_hex(0x141B26), 0);
      lv_obj_set_style_bg_opa(x, LV_OPA_COVER, 0);
      lv_obj_set_style_text_color(x, lv_color_hex(0xE6EDF3), 0);
      lv_obj_set_style_border_color(x, lv_color_hex(0x2A3445), 0);
      lv_obj_set_style_border_width(x, 2, 0);
      for (lv_state_t st : {LV_STATE_CHECKED, LV_STATE_PRESSED}) {
        lv_obj_set_style_bg_color(x, lv_color_hex(0x1F6FE0), (int) LV_PART_SELECTED | (int) st);
        lv_obj_set_style_bg_opa(x, LV_OPA_COVER, (int) LV_PART_SELECTED | (int) st);
        lv_obj_set_style_text_color(x, lv_color_white(), (int) LV_PART_SELECTED | (int) st);
      }
    }
  } else if (lv_obj_check_type(o, &lv_slider_class) || lv_obj_check_type(o, &lv_switch_class)) {
    bool sw = lv_obj_check_type(o, &lv_switch_class);
    lv_obj_set_style_bg_color(o, lv_color_hex(0x2A3445), 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(o, lv_color_hex(0x3D8BFD), (int) LV_PART_INDICATOR | (int) (sw ? LV_STATE_CHECKED : LV_STATE_DEFAULT));
    lv_obj_set_style_bg_color(o, sw ? lv_color_white() : lv_color_hex(0x3D8BFD), LV_PART_KNOB);
  }
  for (uint32_t i = 0; i < lv_obj_get_child_count(o); i++) theme_init(lv_obj_get_child(o, i));
}
inline void theme_walk(lv_obj_t *o, bool light) {
  static const lv_style_prop_t PROPS[] = {LV_STYLE_BG_COLOR, LV_STYLE_TEXT_COLOR, LV_STYLE_BORDER_COLOR, LV_STYLE_ARC_COLOR};
  static const lv_part_t PARTS[] = {LV_PART_MAIN, LV_PART_INDICATOR, LV_PART_KNOB};
  for (auto part : PARTS) for (auto prop : PROPS) {
    lv_style_value_t v;
    if (lv_obj_get_local_style_prop(o, prop, &v, part) != LV_STYLE_RES_FOUND) continue;
    uint32_t c = lv_color_to_u32(v.color) & 0xFFFFFF, n = swap_col(c, light);
    if (n == c) continue;
    v.color = lv_color_hex(n);
    lv_obj_set_local_style_prop(o, prop, v, part);
  }
  for (uint32_t i = 0; i < lv_obj_get_child_count(o); i++) theme_walk(lv_obj_get_child(o, i), light);
}
// self-check: the worst text contrast on a page (WCAG ratio, 3 = the least for large text)
inline float lum(lv_color_t c) {
  auto f = [](float x) { x /= 255.0f; return x <= 0.03928f ? x / 12.92f : powf((x + 0.055f) / 1.055f, 2.4f); };
  return 0.2126f * f(c.red) + 0.7152f * f(c.green) + 0.0722f * f(c.blue);
}
inline void theme_check(lv_obj_t *o, float &worst, std::string &txt, int &n) {
  if (lv_obj_check_type(o, &lv_label_class) && lv_label_get_text(o)[0]) {
    lv_obj_t *b = lv_obj_get_parent(o);
    while (b && lv_obj_get_style_bg_opa(b, LV_PART_MAIN) < 128) b = lv_obj_get_parent(b);
    if (b) {
      float x = lum(lv_obj_get_style_text_color(o, LV_PART_MAIN)), y = lum(lv_obj_get_style_bg_color(b, LV_PART_MAIN));
      float r = (std::max(x, y) + 0.05f) / (std::min(x, y) + 0.05f);
      n++;
      if (r < worst) { worst = r; txt = lv_label_get_text(o); }
    }
  }
  for (uint32_t i = 0; i < lv_obj_get_child_count(o); i++) theme_check(lv_obj_get_child(o, i), worst, txt, n);
}

// ---- clock text (v0.3.4): the C library in ESP-IDF 6 has no "%-I" / "%-d", strftime gave "ERROR"
inline std::string clock_text(const esphome::ESPTime &t, bool ampm, bool h24 = false) {
  char b[16]; int h = t.hour % 12; if (h == 0) h = 12;
  if (h24) { snprintf(b, sizeof(b), "%02d:%02d", (int) t.hour, (int) t.minute); return b; }
  snprintf(b, sizeof(b), "%d:%02d%s", h, (int) t.minute, !ampm ? "" : t.hour < 12 ? " AM" : " PM");
  return b;
}
// night hours, in the clock's style (v0.6.0); the order matches the "Night Hours" select
static const int8_t NIGHT_HOURS[5][2] = {{21, 7}, {22, 7}, {23, 7}, {22, 6}, {23, 8}};
inline std::string hours_options(bool h24) {
  std::string s; char b[32];
  for (auto &p : NIGHT_HOURS) {
    if (h24) snprintf(b, sizeof(b), "%02d:00-%02d:00", p[0], p[1]);
    else snprintf(b, sizeof(b), "%d PM - %d AM", p[0] - 12, p[1]);
    if (!s.empty()) s += '\n';
    s += b;
  }
  return s;
}
// only touch a label when its text changes: no redraw and no allocation otherwise
inline void set_text(lv_obj_t *o, const char *t) { if (strcmp(lv_label_get_text(o), t) != 0) lv_label_set_text(o, t); }
inline std::string date_text(const esphome::ESPTime &t) {
  static const char *const D[] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};
  static const char *const M[] = {"January", "February", "March", "April", "May", "June", "July", "August",
                                  "September", "October", "November", "December"};
  if (t.day_of_week < 1 || t.day_of_week > 7 || t.month < 1 || t.month > 12) return "";
  char b[40]; snprintf(b, sizeof(b), "%s, %s %d", D[t.day_of_week - 1], M[t.month - 1], (int) t.day_of_month);
  return b;
}

// ---- history (v0.3.3): two rings per metric, both in PSRAM
//   fine:   1-minute values, last 2 h (so a new unit draws a graph within minutes)
//   coarse: 5-minute means, last 24 h
// series() hands back whichever covers the data at the requested resolution.
struct History {
  static const int FINE = 120, COARSE = 288, CSTEP = 5;
  float *f = nullptr, *c = nullptr;          // [M_ALL][FINE], [M_ALL][COARSE]
  float acc[M_ALL] = {0}; int accn[M_ALL] = {0};
  float last[M_ALL];
  int fh = 0, ff = 0, ch = 0, cf = 0, ticks = 0;
  long minutes = 0;                          // minutes recorded since boot
  History() {
    f = (float *) heap_caps_malloc(sizeof(float) * M_ALL * FINE, MALLOC_CAP_SPIRAM);
    c = (float *) heap_caps_malloc(sizeof(float) * M_ALL * COARSE, MALLOC_CAP_SPIRAM);
    if (!f) f = new float[M_ALL * FINE];
    if (!c) c = new float[M_ALL * COARSE];
    for (int i = 0; i < M_ALL * FINE; i++) f[i] = NAN;
    for (int i = 0; i < M_ALL * COARSE; i++) c[i] = NAN;
    for (int m = 0; m < M_ALL; m++) last[m] = NAN;
  }
  void sample(int m, float x) {              // once a minute per metric, before tick_minute()
    last[m] = x;
    if (!std::isnan(x)) { acc[m] += x; accn[m]++; }
  }
  void tick_minute() {
    for (int m = 0; m < M_ALL; m++) { f[m * FINE + fh] = last[m]; last[m] = NAN; }
    fh = (fh + 1) % FINE; if (ff < FINE) ff++;
    minutes++;
    if (++ticks >= CSTEP) {
      ticks = 0;
      for (int m = 0; m < M_ALL; m++) { c[m * COARSE + ch] = accn[m] ? acc[m] / accn[m] : NAN; acc[m] = 0; accn[m] = 0; }
      ch = (ch + 1) % COARSE; if (cf < COARSE) cf++;
    }
  }
  float fine_at(int m, int i) const { return f[m * FINE + (fh - ff + i + FINE) % FINE]; }
  float coarse_at(int m, int i) const { return c[m * COARSE + (ch - cf + i + COARSE) % COARSE]; }
  // oldest first into out[], at most maxn values; step = minutes per value. Returns the count.
  int series(int m, float *out, int maxn, int &step) const {
    if (minutes <= FINE) {                   // everything since boot is still in the fine ring
      int k = std::max(1, (ff + maxn - 1) / maxn), n = 0;
      step = k;
      for (int i = ff % k; i < ff; i += k) {  // the newest group is always complete
        float s = 0; int cnt = 0;
        for (int j = 0; j < k; j++) { float x = fine_at(m, i + j); if (!std::isnan(x)) { s += x; cnt++; } }
        out[n++] = cnt ? s / cnt : NAN;
      }
      return n;
    }
    int k = std::max(1, (cf + maxn - 1) / maxn), n = 0;
    step = k * CSTEP;
    for (int i = cf % k; i < cf; i += k) {
      float s = 0; int cnt = 0;
      for (int j = 0; j < k; j++) { float x = coarse_at(m, i + j); if (!std::isnan(x)) { s += x; cnt++; } }
      out[n++] = cnt ? s / cnt : NAN;
    }
    return n;
  }
};
inline History &history() { static History h; return h; }

inline float c_to_f(float c) { return c * 9.0f / 5.0f + 32.0f; }

// value text for a tile; units: 0 = F, 1 = C
inline void fmt_value(char *buf, size_t n, int m, float x, int units) {
  if (std::isnan(x)) { snprintf(buf, n, "--"); return; }
  switch (m) {
    case M_AH: snprintf(buf, n, "%.1f", x); break;
    case M_TEMP: case M_DP: snprintf(buf, n, "%.1f", units ? x : c_to_f(x)); break;
    case M_HUM: snprintf(buf, n, "%.0f", x); break;
    case M_PM: snprintf(buf, n, x < 10 ? "%.1f" : "%.0f", x); break;
    default: snprintf(buf, n, "%.0f", x); break;
  }
}

static const char *const TITLE[] = {"CO2", "PM2.5", "VOC", "NOx", "Temperature", "Humidity", "Absolute humidity", "Dew point", "Air quality"};
inline const char *unit_text(int m, int units) {
  switch (m) {
    case M_AQ: return "of 100";
    case M_CO2: return "ppm";
    case M_PM: return "ug/m3";
    case M_VOC: case M_NOX: return "index";
    case M_AH: return "g/m3";
    case M_TEMP: case M_DP: return units ? "\u00B0C" : "\u00B0F";
    default: return "%";
  }
}
// ---- v0.7.0: air score, feels-like, mold watch
// 100 = clean air, 80 / 60 / 40 / 20 = the ring's steps; the worst of the four readings sets it
inline float air_score(float co2, float voc, float nox, float pm_aqi) {
  if (combined(co2, voc, nox, pm_aqi) < 0) return NAN;
  auto pos = [](float x, const float *e, float lo, float hi) {
    int b = 0; while (b < 4 && x > e[b]) b++;
    float a = b ? e[b - 1] : lo, z = b < 4 ? e[b] : hi, f = (x - a) / (z - a);
    return b + (f < 0 ? 0 : f > 1 ? 1 : f);
  };
  static const float PA[4] = {50, 100, 150, 200};
  float w = std::max({pos(co2, SCALE[M_CO2].e, 400, 2500), pos(pm_aqi, PA, 0, 300), pos(voc, SCALE[M_VOC].e, 0, 500),
                      std::isnan(nox) ? 0.0f : pos(nox, SCALE[M_NOX].e, 0, 350)});
  float s = 100 - 20 * w;
  return s < 0 ? 0 : s;
}
// apparent temperature indoors (Steadman, no wind, no sun), C
inline float feels_like(float t, float rh) {
  if (std::isnan(t) || std::isnan(rh)) return NAN;
  float e = rh / 100.0f * 6.105f * expf(17.27f * t / (237.7f + t));
  return t + 0.33f * e - 4.0f;
}
// mold watch: one flag per 5 minutes for the last 24 h. Damp = room humidity 65 % or more, or the
// coldest inside surface (estimated from the outdoor temperature) at 80 % or more.
struct Mold {
  uint8_t r[288] = {0}; int head = 0, n = 0, wet = 0; float surf = NAN;
  void add(float t, float rh, float t_out) {
    surf = NAN;
    if (std::isnan(t) || std::isnan(rh)) return;
    surf = rh;
    if (!std::isnan(t_out) && t_out < t) {
      float ts = t - 0.3f * (t - t_out);
      auto ps = [](float x) { return expf(17.62f * x / (243.12f + x)); };
      surf = rh * ps(t) / ps(ts); if (surf > 100) surf = 100;
    }
    bool w = rh >= 65 || surf >= 80;
    if (n == 288) wet -= r[head]; else n++;
    r[head] = w; wet += w; head = (head + 1) % 288;
  }
  float hours() const { return wet * 5 / 60.0f; }
  int level() const { float x = hours(); return x >= 12 ? 2 : x >= 4 ? 1 : 0; }
};
inline int &bench() { static int b = 0; return b; }   // last scroll test, 0.1 ms per frame
inline Mold &mold() { static Mold m; return m; }
static const char *const MOLD_NAME[] = {"low", "watch", "high"};

// level of one reading (0 = recommended .. 4), -1 = no data. PM2.5 is rated from its AQI by the caller.
inline int metric_level(int m, float x) {
  if (std::isnan(x)) return -1;
  if (m <= M_NOX && x <= 0) return -1;
  return scale_level(m, x);
}
// what the reading is + the recommended indoor range, in the chosen temperature unit
inline void explain(char *b, size_t n, int m, int un) {
  switch (m) {
    case M_CO2: snprintf(b, n, "Carbon dioxide from breathing. Recommended indoors: below 1000 ppm. Higher means the room needs fresh air."); break;
    case M_PM: snprintf(b, n, "Fine particles from cooking, smoke, candles and dust. Recommended: below 9 ug/m3 on average. Short peaks from cooking are normal."); break;
    case M_VOC: snprintf(b, n, "Smells and chemicals from cleaning sprays, paint and cooking. 100 is normal for this room. Recommended: below 150."); break;
    case M_NOX: snprintf(b, n, "Combustion gases from gas burners and traffic. 1 is clean air. Recommended: below 50."); break;
    case M_TEMP: snprintf(b, n, "Room temperature. Recommended indoors: %s.", un ? "20 to 25 \u00B0C" : "68 to 77 \u00B0F"); break;
    case M_HUM: snprintf(b, n, "Relative humidity. Recommended indoors: 30 to 50 %%. Above 60 %% helps mould grow."); break;
    case M_AQ: snprintf(b, n, "One score from CO2, particles, VOC and NOx. 100 is clean air, and the worst of the four sets it. Recommended: above 80."); break;
    case M_AH: snprintf(b, n, "How much water is in the air. Recommended: 6 to 11 g/m3. If it is lower outside, opening a window dries the room."); break;
    default: snprintf(b, n, "Surfaces colder than this get wet, such as windows in winter. Recommended: %s.", un ? "3 to 13 \u00B0C" : "37 to 55 \u00B0F"); break;
  }
}
// a number under the scale bar
inline void fmt_edge(char *b, size_t n, int m, float v, int un) {
  if ((m == M_TEMP || m == M_DP) && !un) v = c_to_f(v);
  if (fabsf(v) >= 20 || v == roundf(v)) snprintf(b, n, "%.0f", v); else snprintf(b, n, "%.1f", v);
}
// colour bar with the band edges and a marker at the current value; box is 432 x 46
inline void scale_bar(lv_obj_t *box, int m, float cur, int un) {
  static int key = -1; static lv_obj_t *mark = nullptr;
  const Scale &s = SCALE[m]; const int W = 432;
  auto X = [&](float v) { float f = (v - s.lo) / (s.hi - s.lo); f = f < 0 ? 0 : f > 1 ? 1 : f; return (int) lroundf(f * W); };
  int k = m * 4 + un * 2 + (theme_light() ? 1 : 0);
  if (k != key) {
    key = k; lv_obj_clean(box);
    for (int i = 0; i <= s.n; i++) {
      int x0 = i == 0 ? 0 : X(s.e[i - 1]) + 1, x1 = i == s.n ? W : X(s.e[i]) - 1;
      lv_obj_t *o = lv_obj_create(box); lv_obj_remove_style_all(o);
      lv_obj_set_pos(o, x0, 6); lv_obj_set_size(o, x1 - x0 < 2 ? 2 : x1 - x0, 12);
      lv_obj_set_style_bg_color(o, lv_color_hex(LEVEL_COL[s.l[i]]), 0); lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
      lv_obj_set_style_radius(o, 3, 0);
      if (i == s.n) break;
      char b[12]; fmt_edge(b, sizeof(b), m, s.e[i], un);
      lv_obj_t *t = lv_label_create(box);
      lv_obj_set_style_text_font(t, &lv_font_montserrat_14, 0); lv_obj_set_style_text_color(t, th(0x8B98A9), 0);
      lv_obj_set_style_text_align(t, LV_TEXT_ALIGN_CENTER, 0);
      lv_obj_set_width(t, 44); lv_label_set_text(t, b);
      int tx = X(s.e[i]) - 22; lv_obj_set_pos(t, tx < 0 ? 0 : tx > W - 44 ? W - 44 : tx, 26);
    }
    mark = lv_obj_create(box); lv_obj_remove_style_all(mark);
    lv_obj_set_size(mark, 4, 24); lv_obj_set_style_radius(mark, 2, 0);
    lv_obj_set_style_bg_color(mark, th(0xE6EDF3), 0); lv_obj_set_style_bg_opa(mark, LV_OPA_COVER, 0);
  }
  if (mark == nullptr) return;
  lv_obj_set_hidden(mark, std::isnan(cur));
  if (!std::isnan(cur)) { int mx = X(cur) - 2; lv_obj_set_pos(mark, mx < 0 ? 0 : mx > W - 4 ? W - 4 : mx, 0); }
}
// the same table for the browser page (GET /scale)
inline std::string scale_json() {
  std::string s = "["; char b[24];
  for (int m = 0; m < M_ALL; m++) {
    const Scale &c = SCALE[m];
    snprintf(b, sizeof(b), "%s{\"lo\":%g,\"hi\":%g", m ? "," : "", c.lo, c.hi); s += b;
    s += ",\"e\":[";
    for (int i = 0; i < c.n; i++) { snprintf(b, sizeof(b), "%s%g", i ? "," : "", c.e[i]); s += b; }
    s += "],\"l\":[";
    for (int i = 0; i <= c.n; i++) { snprintf(b, sizeof(b), "%s%d", i ? "," : "", c.l[i]); s += b; }
    s += "]}";
  }
  return s + "]";
}

}  // namespace nudesk
