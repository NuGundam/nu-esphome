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
static const uint32_t LEVEL_COL[] = {0x68D391, 0xF0C060, 0xF0A050, 0xE87C6E, 0xC084FC, 0xC084FC};
static const uint32_t WARM_COL = 0x3D8BFD;   // warming up / no data
static const uint32_t COMFORT_COL = 0x5DADE2; // temperature and humidity tiles (no health level)

inline int score_co2(float c) { return (c <= 600) ? 0 : (c <= 800) ? 1 : (c <= 1000) ? 2 : (c <= 1400) ? 3 : 4; }
inline int score_voc(float v) { return (v <= 150) ? 0 : (v <= 250) ? 1 : (v <= 350) ? 2 : (v <= 450) ? 3 : 4; }
inline int score_nox(float n) { return (n <= 5) ? 0 : (n <= 10) ? 1 : (n <= 20) ? 2 : (n <= 50) ? 3 : 4; }
inline int score_pm(float a) { return (a <= 25) ? 0 : (a <= 50) ? 1 : (a <= 100) ? 2 : (a <= 150) ? 3 : 4; }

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
// ---- bands, colours and notes (v0.11.0: the same as the house HVAC card). One table for the tiles, the scale
// bars, the "What it means" page and the browser page. Each band ends at `to`; temperatures in C.
struct Band { float to; uint32_t col; const char *name, *note; };
struct Scale { float lo, hi; int n; Band s[7]; const char *what, *rec_f, *rec_c, *sensor; };   // n = edges = bands - 1
static const Scale SCALE[M_ALL] = {
  {400, 1800, 4, {{600, 0x68D391, "Excellent", "close to outdoor air (about 420)"}, {800, 0xF0C060, "Good", "well ventilated"},
    {1000, 0xF0A050, "Moderate", "stuffy, needs more fresh air"}, {1400, 0xE87C6E, "Sensitive", "drowsiness, poorer focus"},
    {1800, 0xC084FC, "Unhealthy", "headaches, ventilate now"}},
   "Carbon dioxide from breathing. It shows how well the room is ventilated for the people in it.",
   "Under 800 ppm while the room is in use, under 1000 ppm in a bedroom overnight.", nullptr,
   "Sensirion SEN66, measured directly. If it reads well above 420 ppm in fresh outdoor air, calibrate it in expert mode."},
  {0, 80, 4, {{4.5f, 0x68D391, "Excellent", "very clean air"}, {9.0f, 0xF0C060, "Good", "EPA Good"},
    {35.4f, 0xF0A050, "Moderate", "EPA Moderate"}, {55.4f, 0xE87C6E, "Sensitive", "unhealthy for sensitive groups"},
    {80, 0xC084FC, "Unhealthy", "EPA Unhealthy, find the source"}},
   "Fine particles from smoke, cooking, candles and fine dust. The rating averages the last hours, like the US EPA index.",
   "Under 9 ug/m3 on average. WHO guideline: 15 over 24 hours, 5 over a year. Short cooking peaks are normal; run the range hood.", nullptr,
   "Sensirion SEN66 laser counter, about +/-(5 ug/m3 + 5 %). Fog or very damp air makes it read high."},
  {0, 500, 4, {{150, 0x68D391, "Excellent", "normal or below normal"}, {250, 0xF0C060, "Good", "some activity (cooking, people)"},
    {350, 0xF0A050, "Moderate", "noticeable, ventilate"}, {450, 0xE87C6E, "Sensitive", "strong source, find it"},
    {500, 0xC084FC, "Unhealthy", "ventilate hard"}},
   "Volatile organic compounds from cooking, cleaning products, people, new furniture and musty mold. 100 is normal for this room.",
   "Around 100 or below. Above 250, look for a source: cooking, cleaning, new furniture or a musty smell.", nullptr,
   "An index from 1 to 500, not a concentration. It learns the room over days, so two units can differ in the same air."},
  {0, 60, 4, {{5, 0x68D391, "Excellent", "baseline, no combustion"}, {10, 0xF0C060, "Good", "faint, such as a stove nearby"},
    {20, 0xF0A050, "Moderate", "cooking on gas, traffic"}, {50, 0xE87C6E, "Sensitive", "strong source, ventilate"},
    {60, 0xC084FC, "Unhealthy", "run the hood, find the source"}},
   "Nitrogen oxides from combustion: gas stove, fireplace, car exhaust, wildfire smoke. 1 is normal; a rise means something is burning.",
   "It should sit at 1. Run the range hood whenever a gas stove is on.", nullptr,
   "An index from 1 to 500, not a concentration. It needs about 5 minutes to settle after power-up."},
  {4.444f, 32.222f, 4, {{15.556f, 0x5AA6E8, "Cold", "too cold to sit in"}, {20.0f, 0x74B9E8, "Cool", "good for sleep"},
    {24.444f, 0x68D391, "Comfortable", "typical clothing (ASHRAE 55)"}, {26.667f, 0xF0C060, "Warm", "sluggish, poorer sleep"},
    {32.222f, 0xE8704A, "Hot", "heat stress for some"}},
   "Air temperature. Comfort also depends on humidity, air movement and clothing.",
   "68 to 76 \u00B0F by day, 60 to 67 \u00B0F for sleep.", "20 to 24 \u00B0C by day, 16 to 19 \u00B0C for sleep.",
   "Sensirion SEN66, about +/-0.8 \u00B0F (0.45 \u00B0C). The unit warms itself a little; correct it in expert mode."},
  {0, 100, 4, {{30, 0x74B9E8, "Dry", "static, dry eyes and skin, viruses last longer"}, {40, 0x90B8D8, "Low", "slightly dry"},
    {60, 0x68D391, "Ideal", "fewest mites, mold, bacteria, viruses"}, {70, 0xF0C060, "High", "dust mites thrive"},
    {100, 0xE87C6E, "Very high", "mold and condensation"}},
   "How full the air is of moisture for its temperature. The same water reads higher in colder air.",
   "40 to 60 %. In cold weather go lower to keep windows dry: about 35 % at 20 \u00B0F outside, 25 % at 0 \u00B0F.",
   "40 to 60 %. In cold weather go lower to keep windows dry: about 35 % at -7 \u00B0C outside, 25 % at -18 \u00B0C.",
   "Sensirion SEN66, about +/-4.5 %."},
  {4, 16, 4, {{6, 0x5AA6E8, "Very dry", "winter-dry, under 30 % humidity"}, {8.5f, 0x74B9E8, "Dry", "about 30 to 45 % in a warm room"},
    {10.5f, 0x68D391, "OK", "comfortable"}, {12, 0xF0A050, "Elevated", "damp, start drying the room"},
    {16, 0xE87C6E, "High", "mold risk on cool surfaces"}},
   "Grams of water in each cubic metre of air. Unlike humidity it does not change with temperature.",
   "8.5 to 10.5 g/m3. A window dries the room only when the air outside is at least 1 g/m3 lower.", nullptr,
   "Calculated from temperature and humidity. A 4.5 % humidity error is about 0.9 g/m3."},
  {-1.111f, 23.889f, 6, {{4.444f, 0x74B9E8, "Very dry", "static, dry skin"}, {10.0f, 0x90B8D8, "Dry", "crisp"},
    {12.778f, 0x68D391, "Pleasant", "ideal indoors"}, {15.556f, 0x8FD0A8, "Comfortable", "fine, a little humid"},
    {18.333f, 0xF0C060, "Muggy", "sticky, mold risk"}, {21.111f, 0xF0A050, "Uncomfortable", "high mold risk"},
    {23.889f, 0xE87C6E, "Oppressive", "condensation on cool surfaces"}},
   "The temperature at which this air starts to condense. The best single number for how muggy it feels and for mold risk.",
   "45 to 55 \u00B0F. Below 55 \u00B0F keeps mold and musty smells away. Surfaces colder than the dew point get wet.",
   "7 to 13 \u00B0C. Below 13 \u00B0C keeps mold and musty smells away. Surfaces colder than the dew point get wet.",
   "Calculated from temperature and humidity. A 4.5 % humidity error is about 2.5 \u00B0F (1.4 \u00B0C)."},
  {0, 100, 4, {{20, 0xC084FC, "Unhealthy", "ventilate now, find the source"}, {40, 0xE87C6E, "Sensitive", "open a window or run a fan"},
    {60, 0xF0A050, "Moderate", "air the room when you can"}, {80, 0xF0C060, "Good", "slightly raised, nothing to do"},
    {100, 0x68D391, "Excellent", "clean air"}},
   "One score from CO2, particles, VOC and NOx. 100 is clean air, and the worst of the four sets it.",
   "Above 80.", nullptr, "Worked out by the unit from its four air readings."},
};
inline int scale_band(int m, float x) { const Scale &s = SCALE[m]; int i = 0; while (i < s.n && x > s.s[i].to) i++; return i; }
inline uint32_t band_col(int m, int b) { return SCALE[m].s[b].col; }
inline const char *rec_text(int m, int un) { return un && SCALE[m].rec_c ? SCALE[m].rec_c : SCALE[m].rec_f; }
// how far the dew point is from comfortable (0 .. 4), for the advice line only
inline int score_dp(float d) {
  return d < -4 ? 3 : d < 0 ? 2 : d < 3 ? 1 : d <= 13 ? 0 : d <= 16 ? 1 : d <= 18.5f ? 2 : d <= 21 ? 3 : 4;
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
  {0x68D391, 0x1B7F47}, {0xF0C060, 0xA87400}, {0xF0A050, 0xBC5A00}, {0xE87C6E, 0xC23B2B}, {0xC084FC, 0x7C3FC4},   // bands (v0.11.0)
  {0x5AA6E8, 0x1D6DB5}, {0x74B9E8, 0x2473A6}, {0x90B8D8, 0x4A6F8E}, {0x8FD0A8, 0x3B7A55}, {0xE8704A, 0xBF4418},
};
inline bool &theme_light() { static bool l = false; return l; }
inline uint32_t swap_col(uint32_t c, bool light) {
  for (auto &p : THEME) if (p[light ? 0 : 1] == c) return p[light ? 1 : 0];
  return c;
}
// v0.20.1: ring, tile borders, graph line and scale colours in the light theme. The light partners above are dark enough
// for small text, but over a large area the yellow one looks brown.
static const uint32_t FILL[][2] = {
  {0x68D391, 0x34B36B}, {0xF0C060, 0xE8AC10}, {0xF0A050, 0xEE8420}, {0xE87C6E, 0xE0574A}, {0xC084FC, 0xA866E8},
  {0x5AA6E8, 0x3F93DF}, {0x74B9E8, 0x4FA3DB}, {0x90B8D8, 0x6FA0C6}, {0x8FD0A8, 0x62B585}, {0xE8704A, 0xE4602F},
};
inline uint32_t swap_fill(uint32_t c, bool light) {
  for (auto &p : FILL) if (p[light ? 0 : 1] == c) return p[light ? 1 : 0];
  return swap_col(c, light);
}
inline lv_color_t thf(uint32_t dark) { return lv_color_hex(theme_light() ? swap_fill(dark, true) : dark); }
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
    uint32_t c = lv_color_to_u32(v.color) & 0xFFFFFF, n = prop == LV_STYLE_BORDER_COLOR || prop == LV_STYLE_ARC_COLOR ? swap_fill(c, light) : swap_col(c, light);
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
// night hours in the clock's style: "10 PM", "10:30 PM" or "22:30"; m = minutes after midnight (v0.16.0: any start and end)
inline std::string time_text(int m, bool h24) {
  char b[16]; int h = m / 60, h12 = h % 12 ? h % 12 : 12;
  if (h24) snprintf(b, sizeof(b), "%02d:%02d", h, m % 60);
  else if (m % 60) snprintf(b, sizeof(b), "%d:%02d %s", h12, m % 60, h < 12 ? "AM" : "PM");
  else snprintf(b, sizeof(b), "%d %s", h12, h < 12 ? "AM" : "PM");
  return b;
}
inline std::string time_options(bool h24) {                // every half hour of the day
  std::string s;
  for (int i = 0; i < 48; i++) { if (i) s += '\n'; s += time_text(i * 30, h24); }
  return s;
}
inline std::string night_text(int from, int to, bool h24) { return from == to ? "off" : to - from >= 1440 ? "all day" : time_text(from, h24) + " - " + time_text(to, h24); }
inline bool in_night(int now, int from, int to) { return from <= to ? now >= from && now < to : now >= from || now < to; }    // same start and end = no night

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

// ---- stopwatch (v0.15.1): longest run of each job in ms since boot or since POST /set?k=perf ----
enum { PF_UPDATE, PF_DETAIL, PF_GRAPH, PF_SAVER, PF_STATE, PF_N };
inline uint32_t *perf() { static uint32_t us[PF_N] = {0}; return us; }
struct Timed {
  int i; uint32_t t0;
  explicit Timed(int i) : i(i), t0(micros()) {}
  ~Timed() { uint32_t d = micros() - t0; if (d > perf()[i]) perf()[i] = d; }
};

// set a colour only when it is another one: LVGL redraws the object at every set, changed or not
inline void border_col(lv_obj_t *o, lv_color_t c) { if (!lv_color_eq(lv_obj_get_style_border_color(o, LV_PART_MAIN), c)) lv_obj_set_style_border_color(o, c, 0); }
inline void text_col(lv_obj_t *o, lv_color_t c) { if (!lv_color_eq(lv_obj_get_style_text_color(o, LV_PART_MAIN), c)) lv_obj_set_style_text_color(o, c, 0); }
inline void arc_col(lv_obj_t *o, lv_color_t c) { if (!lv_color_eq(lv_obj_get_style_arc_color(o, LV_PART_INDICATOR), c)) lv_obj_set_style_arc_color(o, c, LV_PART_INDICATOR); }

// ---- the 24 h graph (v0.15.1): written straight into the canvas instead of about 600 line objects.
// y[x] = height of the curve in each column, NAN = no data; nullptr = only the grid.
inline void graph_draw(lv_obj_t *cv, const float *y, lv_color_t col, lv_color_t bg, lv_color_t grid, int pt, int pb) {
  lv_draw_buf_t *d = lv_canvas_get_draw_buf(cv);
  if (d == nullptr || d->data == nullptr || d->header.cf != LV_COLOR_FORMAT_RGB565) return;
  const int W = std::min<int>(d->header.w, 480), H = d->header.h;
  auto mix = [](uint16_t b, uint16_t f, int a) -> uint16_t {              // a = 0..255
    int r = b >> 11, g = b >> 5 & 63, u = b & 31;
    r += ((f >> 11) - r) * a / 255; g += ((f >> 5 & 63) - g) * a / 255; u += ((f & 31) - u) * a / 255;
    return (uint16_t) (r << 11 | g << 5 | u);
  };
  uint16_t b0 = lv_color_to_u16(bg), g0 = lv_color_to_u16(grid), f0 = lv_color_to_u16(col), b1 = mix(b0, f0, 51), g1 = mix(g0, f0, 51);
  static float top[480], bot[480];                                        // the line's upper and lower edge in each column
  for (int x = 0; x < W; x++) {
    top[x] = bot[x] = NAN;
    if (y == nullptr || std::isnan(y[x])) continue;
    float l = x > 0 && !std::isnan(y[x - 1]) ? (y[x] + y[x - 1]) / 2 : y[x], r = x + 1 < W && !std::isnan(y[x + 1]) ? (y[x] + y[x + 1]) / 2 : y[x];
    top[x] = std::min({l, y[x], r}) - 1.0f; bot[x] = std::max({l, y[x], r}) + 2.0f;
  }
  for (int r = 0; r < H; r++) {
    uint16_t *p = (uint16_t *) (d->data + r * d->header.stride);
    bool gl = r == pt || r == pt + (H - pt - pb) / 2 || r == H - pb;
    for (int x = 0; x < W; x++) {
      if (std::isnan(top[x]) || r + 1 <= top[x]) { p[x] = gl ? g0 : b0; continue; }
      float cov = std::min(r + 1.0f, bot[x]) - std::max((float) r, top[x]);
      uint16_t under = r + 0.5f > (top[x] + bot[x]) / 2 ? (gl ? g1 : b1) : (gl ? g0 : b0);
      p[x] = cov <= 0 ? under : cov >= 1 ? f0 : mix(under, f0, (int) (cov * 255));
    }
  }
  lv_obj_invalidate(cv);
}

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
  static const float PA[4] = {25, 50, 100, 150}, CE[4] = {600, 800, 1000, 1400}, VE[4] = {150, 250, 350, 450}, NE[4] = {5, 10, 20, 50};
  float w = std::max({pos(co2, CE, 400, 2500), pos(pm_aqi, PA, 0, 300), pos(voc, VE, 0, 500),
                      std::isnan(nox) ? 0.0f : pos(nox, NE, 0, 100)});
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

// which band of SCALE a reading is in, -1 = no data. PM2.5 is rated from its AQI by the caller.
inline int metric_level(int m, float x) {
  if (std::isnan(x)) return -1;
  if (m <= M_NOX && x <= 0) return -1;
  return scale_band(m, x);
}
// a number under the scale bar
inline void fmt_edge(char *b, size_t n, int m, float v, int un) {
  if ((m == M_TEMP || m == M_DP) && !un) v = c_to_f(v);
  if (fabsf(v) >= 20 || v == roundf(v)) snprintf(b, n, "%.0f", v); else snprintf(b, n, "%.1f", v);
}
// colour bar with the band edges and a marker at the current value; box is 432 x 46
inline void scale_bar(lv_obj_t *box, int m, float cur, int un, int which = 0) {   // which: 0 graph page, 1 meaning page
  static int keys[2] = {-1, -1}; static lv_obj_t *marks[2] = {nullptr, nullptr};
  int &key = keys[which]; lv_obj_t *&mark = marks[which];
  const Scale &s = SCALE[m]; const int W = 432;
  auto X = [&](float v) { float f = (v - s.lo) / (s.hi - s.lo); f = f < 0 ? 0 : f > 1 ? 1 : f; return (int) lroundf(f * W); };
  int k = m * 4 + un * 2 + (theme_light() ? 1 : 0);
  if (k != key) {
    key = k; lv_obj_clean(box);
    for (int i = 0; i <= s.n; i++) {
      int x0 = i == 0 ? 0 : X(s.s[i - 1].to) + 1, x1 = i == s.n ? W : X(s.s[i].to) - 1;
      lv_obj_t *o = lv_obj_create(box); lv_obj_remove_style_all(o);
      lv_obj_set_pos(o, x0, 6); lv_obj_set_size(o, x1 - x0 < 2 ? 2 : x1 - x0, 12);
      lv_obj_set_style_bg_color(o, thf(s.s[i].col), 0); lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
      lv_obj_set_style_radius(o, 3, 0);
      if (i == s.n) break;
      char b[12]; fmt_edge(b, sizeof(b), m, s.s[i].to, un);
      lv_obj_t *t = lv_label_create(box);
      lv_obj_set_style_text_font(t, &lv_font_montserrat_14, 0); lv_obj_set_style_text_color(t, th(0x8B98A9), 0);
      lv_obj_set_style_text_align(t, LV_TEXT_ALIGN_CENTER, 0);
      lv_obj_set_width(t, 44); lv_label_set_text(t, b);
      int tx = X(s.s[i].to) - 22; lv_obj_set_pos(t, tx < 0 ? 0 : tx > W - 44 ? W - 44 : tx, 26);
    }
    mark = lv_obj_create(box); lv_obj_remove_style_all(mark);
    lv_obj_set_size(mark, 4, 24); lv_obj_set_style_radius(mark, 2, 0);
    lv_obj_set_style_bg_color(mark, th(0xE6EDF3), 0); lv_obj_set_style_bg_opa(mark, LV_OPA_COVER, 0);
  }
  if (mark == nullptr) return;
  lv_obj_set_hidden(mark, std::isnan(cur));
  if (!std::isnan(cur)) { int mx = X(cur) - 2; lv_obj_set_pos(mark, mx < 0 ? 0 : mx > W - 4 ? W - 4 : mx, 0); }
}
// "What it means" (v0.11.0): one row per band, then the recommended range and a note on the sensor. box is 432 wide
inline void band_list(lv_obj_t *box, int m, int band, int un) {
  static int key = -1;
  int k = ((m * 8 + band + 1) * 2 + un) * 2 + (theme_light() ? 1 : 0);
  if (k == key) return;
  key = k; lv_obj_clean(box);
  const Scale &s = SCALE[m];
  auto text = [&](int x, int y, int w, const lv_font_t *f, uint32_t c, const char *t) {
    lv_obj_t *o = lv_label_create(box);
    lv_obj_set_pos(o, x, y); lv_obj_set_width(o, w); lv_label_set_long_mode(o, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_font(o, f, 0); lv_obj_set_style_text_color(o, th(c), 0); lv_label_set_text(o, t);
    lv_obj_update_layout(o); return (int) lv_obj_get_height(o);
  };
  int y = 0; char a[12], b[12], r[28];
  for (int i = 0; i <= s.n; i++) {
    if (i) fmt_edge(a, sizeof(a), m, s.s[i - 1].to, un);
    if (i < s.n) fmt_edge(b, sizeof(b), m, s.s[i].to, un);
    if (i == 0) snprintf(r, sizeof(r), "< %s", b); else if (i == s.n) snprintf(r, sizeof(r), "%s +", a); else snprintf(r, sizeof(r), "%s-%s", a, b);
    lv_obj_t *c = lv_obj_create(box); lv_obj_remove_style_all(c);
    lv_obj_set_pos(c, 0, y + 3); lv_obj_set_size(c, 14, 14); lv_obj_set_style_radius(c, 3, 0);
    lv_obj_set_style_bg_color(c, thf(s.s[i].col), 0); lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
    text(22, y, 142, &lv_font_montserrat_18, s.s[i].col, s.s[i].name);
    text(166, y, 96, &lv_font_montserrat_18, i == band ? 0xE6EDF3 : 0x8B98A9, r);
    int h = text(264, y + 1, 168, &lv_font_montserrat_16, i == band ? 0xE6EDF3 : 0x8B98A9, s.s[i].note);
    y += (h < 22 ? 22 : h) + 10;
  }
  y += 6;
  y += text(0, y, 432, &lv_font_montserrat_14, 0x8B98A9, "RECOMMENDED") + 2;
  y += text(0, y, 432, &lv_font_montserrat_18, 0xE6EDF3, rec_text(m, un)) + 14;
  y += text(0, y, 432, &lv_font_montserrat_14, 0x8B98A9, "SENSOR") + 2;
  text(0, y, 432, &lv_font_montserrat_18, 0xB8C2CF, s.sensor);
}
// ---- particle sizes (v0.14.0). Each number includes the smaller sizes. "Concern" is about the size itself, not the amount now.
struct Size { const char *name, *concern; const char *why, *from; };
static const Size SIZES[4] = {
  {"PM1", "Highest", "Goes deepest into the lungs; the finest can reach the blood. No official limit.",
   "smoke, frying, candles, vaping, car exhaust"},
  {"PM2.5", "High", "Reaches deep into the lungs, linked to heart and lung disease. US limit: 35 over a day.",
   "all of the above, wildfire haze, the finest dust"},
  {"PM4", "Medium", "Reaches the smaller airways. No limit for homes.",
   "vacuuming, dust, mold spores, pet dander"},
  {"PM10", "Lower", "Mostly stops in the nose and throat; can set off asthma and allergies. US limit: 150 over a day.",
   "house dust, lint, mold spores, dust mites"},
};
static const char *const SIZES_NOTE = "Scales are for a whole day; short peaks matter less. Those for PM1 and PM4 are estimates. "
  "Each number includes the smaller sizes. Most pollen is too big to count.";
// where Excellent, Good, Moderate and Sensitive end: EPA AQI 25, 50, 100, 150 for PM2.5 and PM10; PM1 and PM4 are estimates
static const float SIZE_EDGE[4][4] = {{3.5f, 7, 28, 44}, {4.5f, 9, 35, 55}, {12, 23, 90, 140}, {27, 54, 154, 254}};
inline int size_band(int i, float v) { int b = 0; while (b < 4 && v > SIZE_EDGE[i][b]) b++; return b; }
inline float size_pos(int i, float v) {                    // 0 .. 1 along a bar of five equal parts
  int b = size_band(i, v); const float *e = SIZE_EDGE[i];
  float a = b ? e[b - 1] : 0, z = b < 4 ? e[b] : 2 * e[3] - e[2], f = (v - a) / (z - a);
  return (b + (f < 0 ? 0 : f > 1 ? 1 : f)) / 5;
}
// which size the PM tile shows: each reading as a share of its limit (EPA 24 h for PM2.5 and PM10, own estimates for PM1
// and PM4). Tuned with pm_tile_simulation.py on real and made-up air, 2026-12-23: readings smoothed over 45 s; it only
// chooses while the particles are above "Good" (PM2.5 9, PM10 30); a size must lead by 15 % for 45 s and then stays at
// least 5 minutes; back to PM2.5 after 10 minutes of clean air (PM2.5 under 5, PM10 under 20).
// The lead must stay under 20 %: PM1 is never more than PM2.5, so 28 : 35 leaves it at most 25 % ahead.
static const float SIZE_LIMIT[4] = {28, 35, 90, 150};
inline int &pm_lead() { static int l = 1; return l; }
inline void lead_update(const float *v, uint32_t ms) {
  static float a[4]; static bool have = false, moved = false;
  static uint32_t last = 0, dirty = 0, since = 0, sw = 0; static int cand = 1;
  for (int i = 0; i < 4; i++) if (std::isnan(v[i])) return;
  if (!have) { have = true; for (int i = 0; i < 4; i++) a[i] = v[i]; }
  else { float k = 1 - expf(-(float) (ms - last) / 45000.0f); for (int i = 0; i < 4; i++) a[i] += (v[i] - a[i]) * k; }
  last = ms;
  if (a[1] >= 5 || a[3] >= 20) dirty = ms;
  int &cur = pm_lead(), best = cur;
  auto w = [&](int i) { return a[i] / SIZE_LIMIT[i]; };
  if (a[1] >= 9 || a[3] >= 30) { for (int i = 0; i < 4; i++) if (i != best && w(i) > w(best) && w(i) > w(cur) * 1.15f) best = i; }
  else if (ms - dirty >= 600000) best = 1;
  if (best == cur) { cand = cur; return; }
  if (best != cand) { cand = best; since = ms; return; }
  if (ms - since >= 45000 && (!moved || ms - sw >= 300000)) { cur = best; sw = ms; moved = true; }
}
// test hook (POST /set?k=pzt&v=a_b_c_d): pretend sizes for 4 minutes, for the tile and the size list only, never the rating
inline uint32_t &night_test() { static uint32_t t = 0; return t; }     // POST /set?k=nightt&v=1: photos act as if it were night, 4 minutes
struct Fake { float v[4]; uint32_t at = 0; };
inline Fake &pm_fake() { static Fake f; return f; }
inline void pm_test(float *z, uint32_t ms) { Fake &f = pm_fake(); if (f.at && ms - f.at < 240000) for (int i = 0; i < 4; i++) z[i] = f.v[i]; else f.at = 0; }
// what the mix points to, from PM2.5 as a share of PM10
inline const char *size_mix(const float *v) {
  if (std::isnan(v[1]) || std::isnan(v[3])) return "The sensor is starting.";
  if (v[3] < 8) return "Now: very little of any size in the air.";
  float r = v[1] / v[3];
  return r >= 0.7f ? "Now: mostly fine, like smoke or cooking."
       : r <= 0.45f ? "Now: mostly coarse, like stirred-up dust."
                    : "Now: a mix of fine particles and dust.";
}
// full = the page with reasons and sources (432 wide), else the row of four on the graph page (444 x 90)
inline void size_list(lv_obj_t *box, const float *v, bool full) {
  static int keys[2] = {-1, -1}; static lv_obj_t *val[2][4], *mark[4], *mix = nullptr, *mix0 = nullptr;
  int k = theme_light() ? 1 : 0;
  auto text = [&](int x, int y, int w, const lv_font_t *f, lv_color_t c, const char *t, lv_text_align_t al = LV_TEXT_ALIGN_LEFT) {
    lv_obj_t *o = lv_label_create(box);
    lv_obj_set_pos(o, x, y); lv_obj_set_width(o, w); lv_label_set_long_mode(o, LV_LABEL_LONG_MODE_WRAP); lv_obj_set_style_text_align(o, al, 0);
    lv_obj_set_style_text_font(o, f, 0); lv_obj_set_style_text_color(o, c, 0); lv_label_set_text(o, t);
    return o;
  };
  if (k != keys[full]) {
    keys[full] = k; lv_obj_clean(box);
    if (full) {
      mix = text(0, 0, 432, &lv_font_montserrat_18, th(0xE6EDF3), "");
      for (int b = 0; b < 5; b++) text(b * 87, 32, 84, &lv_font_montserrat_14, th(band_col(M_PM, b)), SCALE[M_PM].s[b].name, LV_TEXT_ALIGN_CENTER);
      int y = 56;
      for (int i = 0; i < 4; i++) {
        const Size &s = SIZES[i]; char b[40], f[120];
        text(0, y, 110, &lv_font_montserrat_28, th(0xE6EDF3), s.name);
        snprintf(b, sizeof(b), "Concern: %s", s.concern); text(116, y + 9, 180, &lv_font_montserrat_16, th(0x8B98A9), b);
        val[1][i] = text(292, y + 5, 140, &lv_font_montserrat_22, th(0xE6EDF3), "", LV_TEXT_ALIGN_RIGHT);
        y += 38;
        for (int k = 0; k < 5; k++) {                      // the scale: five equal parts, so every number is readable
          lv_obj_t *p = lv_obj_create(box); lv_obj_remove_style_all(p);
          lv_obj_set_pos(p, k * 87, y + 4); lv_obj_set_size(p, 84, 10); lv_obj_set_style_radius(p, 3, 0);
          lv_obj_set_style_bg_color(p, thf(band_col(M_PM, k)), 0); lv_obj_set_style_bg_opa(p, LV_OPA_COVER, 0);
          if (k == 4) break;
          char n[12]; snprintf(n, sizeof(n), "%g", SIZE_EDGE[i][k]);
          text(k * 87 + 65, y + 18, 42, &lv_font_montserrat_14, th(0x8B98A9), n, LV_TEXT_ALIGN_CENTER);
        }
        mark[i] = lv_obj_create(box); lv_obj_remove_style_all(mark[i]); lv_obj_set_size(mark[i], 4, 18); lv_obj_set_pos(mark[i], 0, y);
        lv_obj_set_style_radius(mark[i], 2, 0); lv_obj_set_style_bg_color(mark[i], th(0xE6EDF3), 0); lv_obj_set_style_bg_opa(mark[i], LV_OPA_COVER, 0);
        y += 37;
        lv_obj_t *o = text(0, y, 432, &lv_font_montserrat_16, th(0xB8C2CF), s.why); lv_obj_update_layout(o); y += lv_obj_get_height(o) + 3;
        snprintf(f, sizeof(f), "From: %s", s.from);
        o = text(0, y, 432, &lv_font_montserrat_16, th(0x8B98A9), f); lv_obj_update_layout(o); y += lv_obj_get_height(o) + 9;
      }
      text(0, y, 432, &lv_font_montserrat_16, th(0x8B98A9), SIZES_NOTE);
    } else {
      mix0 = text(12, 7, 424, &lv_font_montserrat_16, th(0x8B98A9), "");
      for (int i = 0; i < 4; i++) {
        text(4 + i * 109, 31, 109, &lv_font_montserrat_16, th(0x8B98A9), SIZES[i].name, LV_TEXT_ALIGN_CENTER);
        val[0][i] = text(4 + i * 109, 53, 109, &lv_font_montserrat_24, th(0xE6EDF3), "", LV_TEXT_ALIGN_CENTER);
      }
    }
  }
  for (int i = 0; i < 4; i++) {
    char b[24]; if (std::isnan(v[i])) snprintf(b, sizeof(b), "--"); else snprintf(b, sizeof(b), full ? "%.*f ug/m3" : "%.*f", v[i] >= 99.95f ? 0 : 1, v[i]);   // no decimal from 100 up: it must fit one line
    set_text(val[full][i], b);
    lv_obj_set_style_text_color(val[full][i], th(std::isnan(v[i]) ? 0xE6EDF3 : band_col(M_PM, size_band(i, v[i]))), 0);
    if (full) { lv_obj_set_hidden(mark[i], std::isnan(v[i])); if (!std::isnan(v[i])) lv_obj_set_x(mark[i], (int) lroundf(size_pos(i, v[i]) * 428)); }
  }
  if (full) set_text(mix, size_mix(v));
  else { char b[64]; snprintf(b, sizeof(b), "Matters most now: %s. Tap for sources >", SIZES[pm_lead()].name); set_text(mix0, b); }
}
// the same table for the browser page (GET /scale): b = [end, dark colour, light text colour, name, note, light fill colour]
inline std::string scale_json() {
  std::string s = "["; char b[64];
  auto q = [&](const char *t) { s += '"'; s += t; s += '"'; };       // the texts hold no quotes or backslashes
  for (int m = 0; m < M_ALL; m++) {
    const Scale &c = SCALE[m];
    snprintf(b, sizeof(b), "%s{\"lo\":%g,\"hi\":%g,\"w\":", m ? "," : "", c.lo, c.hi); s += b;
    q(c.what); s += ",\"r\":["; q(rec_text(m, 0)); s += ','; q(rec_text(m, 1)); s += "],\"sn\":"; q(c.sensor); s += ",\"b\":[";
    for (int i = 0; i <= c.n; i++) {
      snprintf(b, sizeof(b), "%s[%g,%u,%u,", i ? "," : "", c.s[i].to, (unsigned) c.s[i].col, (unsigned) swap_col(c.s[i].col, true)); s += b;
      q(c.s[i].name); s += ','; q(c.s[i].note); s += ',' + std::to_string((unsigned) swap_fill(c.s[i].col, true)) + ']';
    }
    s += "]";
    if (m == M_PM) {
      s += ",\"pn\":"; q(SIZES_NOTE); s += ",\"pm\":[";
      for (int i = 0; i < 4; i++) {
        const Size &z = SIZES[i]; s += i ? ",[" : "["; q(z.name); s += ','; q(z.concern);
        s += ','; q(z.why); s += ','; q(z.from);
        snprintf(b, sizeof(b), ",[%g,%g,%g,%g]]", SIZE_EDGE[i][0], SIZE_EDGE[i][1], SIZE_EDGE[i][2], SIZE_EDGE[i][3]); s += b;
      }
      s += ']';
    }
    s += '}';
  }
  return s + "]";
}

}  // namespace nudesk
