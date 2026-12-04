#pragma once
// NU-AQI window statistics (nuaqi-common v2.7). Lives next to nuaqi_helpers.h.
#include <cmath>
#include <cstdint>
// ---------------------------------------------------------------------------------------------
// v2.7 (2026-12-02): Home Assistant "statistics" sensor (mean) done on the device.
// Same rules as HA's sensor: a sample is added only when the value differs from the last one
// (HA only sees state CHANGES), the buffer holds the newest `cap` samples, samples older than
// max_age are dropped except the newest one (keep_last_sample), mean is rounded to 2 decimals.
// Checked against 3 days of recorded HA values before use (95-99 % identical).
struct NuStatWin {
  static const int MAXN = 10;
  float v[MAXN];
  uint32_t t[MAXN];
  int n = 0;
  int cap;
  uint32_t max_age_ms;
  float last = NAN;
  NuStatWin(int cap_, uint32_t max_age_s) : cap(cap_ > MAXN ? MAXN : cap_), max_age_ms(max_age_s * 1000UL) {}
  void drop_oldest() {
    for (int i = 1; i < n; i++) { v[i - 1] = v[i]; t[i - 1] = t[i]; }
    n--;
  }
  // call every tick with the current reading; returns the mean (NAN while empty)
  float feed(float x, uint32_t now) {
    if (std::isnan(x)) {
      last = NAN;                       // HA: unavailable is skipped, the next value counts as a change
    } else if (std::isnan(last) || x != last) {
      if (n == cap) drop_oldest();
      v[n] = x; t[n] = now; n++;
      last = x;
    }
    while (n > 1 && (uint32_t) (now - t[0]) > max_age_ms) drop_oldest();
    if (n == 0) return NAN;
    double sum = 0;
    for (int i = 0; i < n; i++) sum += v[i];
    return (float) (std::round(sum / n * 100.0) / 100.0);
  }
};
static inline float nuaqi_round(float x, float mult) { return std::round(x * mult) / mult; }

// v2.10 (2026-12-03): smooth LED fades for the "AQI Pulse" / "AQI Warmup" effects.
// ESPHome's transition re-quantizes the pixel to 8 bits on every step and restarts from a standstill,
// which shows as a judder at the start and end of each fade. Here the effect draws the curve itself on
// every frame: same gamma as the light (2.8, applied after colour x brightness like ESPColorCorrection),
// written raw, with the fraction below one level carried to the next frame (temporal dithering).
struct NuLedDither {
  float e[3] = {0.0f, 0.0f, 0.0f};
  void reset() { e[0] = e[1] = e[2] = 0.0f; }
};
// 0..1 -> 0..1, raised cosine: starts and ends with zero speed, no step at either end.
static inline float nuaqi_ease(float x) {
  if (x <= 0.0f) return 0.0f;
  if (x >= 1.0f) return 1.0f;
  return 0.5f - 0.5f * cosf(3.14159265f * x);
}
// w = envelope 0..1, r/g/b = colour 0..1, bright = light brightness 0..1.
template<typename L>
static inline void nuaqi_led_write(L &it, NuLedDither &d, float r, float g, float b, float bright, float w) {
  const float ch[3] = {r, g, b};
  uint8_t out[3];
  for (int i = 0; i < 3; i++) {
    const float lin = ch[i] * bright * w;
    if (!(lin > 0.0f)) { d.e[i] = 0.0f; out[i] = 0; continue; }
    const float v = 255.0f * powf(lin > 1.0f ? 1.0f : lin, 2.8f) + d.e[i];
    int n = (int) floorf(v + 0.5f);
    if (n < 0) n = 0;
    if (n > 255) n = 255;
    d.e[i] = v - (float) n;
    out[i] = (uint8_t) n;
  }
  for (int32_t k = 0; k < it.size(); k++) {
    it[k].set_red_raw(out[0]);
    it[k].set_green_raw(out[1]);
    it[k].set_blue_raw(out[2]);
  }
}
