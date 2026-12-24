// nu_sd.h (v0.13.0) - photos on the memory card: /NUAQI/00001.JPG, 00002.JPG, ... (480 x 800 JPEG, FAT32 card).
// Card slot of the CrowPanel Advance 5.0: MOSI IO6, MISO IO4, CLK IO5, no chip select. Elecrow's examples use SPI;
// their wiki lists the chip select as 3.3 V, which would need the card's own 1-bit mode. So: SPI first, then 1-bit.
// The board's function switch must be on the card setting; the pins are shared with the speaker, which is not used.
// Every card access runs in one worker task: the main loop never waits for the card, the web server waits for its answer.
#pragma once
#include <algorithm>
#include <atomic>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include "driver/gpio.h"
#include "driver/sdmmc_host.h"
#include "driver/sdspi_host.h"
#include "driver/spi_master.h"
#include "esp_heap_caps.h"
#include "esp_vfs_fat.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "sdmmc_cmd.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"

namespace nusd {
using esphome::millis;
static const char *const DIR_ = "/sd/NUAQI";
static const size_t MAX_PHOTOS = 1000, MAX_FILE = 300 * 1024;
static const gpio_num_t P_CMD = GPIO_NUM_6, P_D0 = GPIO_NUM_4, P_CLK = GPIO_NUM_5;

struct State {
  std::mutex mu;                                           // guards ids; the rest is written by the worker only
  std::vector<uint16_t> ids;                               // sorted
  std::atomic<uint32_t> gen{1}, total_mb{0}, free_mb{0}, tried{0};
  std::atomic<int> st{0};                                  // 0 no card, 1 ready, 2 card without a FAT32 file system
  sdmmc_card_t *card = nullptr; bool spi = false;
  QueueHandle_t q = nullptr;
};
inline State &s() { static State x; return x; }
inline uint32_t gen() { return s().gen; }
inline size_t count() { std::lock_guard<std::mutex> l(s().mu); return s().ids.size(); }
// copy of the list; with `g` it also stores the new generation and empties `bag`
inline std::vector<uint16_t> list(uint32_t *g = nullptr, std::vector<uint16_t> *bag = nullptr) {
  std::lock_guard<std::mutex> l(s().mu);
  if (g) { *g = s().gen; if (bag) bag->clear(); }
  return s().ids;
}
inline void path(char *b, size_t n, uint32_t id) { snprintf(b, n, "%s/%05u.JPG", DIR_, (unsigned) id); }

// ---- in the worker task ----
inline void space() {
  uint64_t t = 0, f = 0;
  if (esp_vfs_fat_info("/sd", &t, &f) == ESP_OK) { s().total_mb = t >> 20; s().free_mb = f >> 20; }
}
inline void unmount() {
  State &x = s();
  if (x.card) { esp_vfs_fat_sdcard_unmount("/sd", x.card); x.card = nullptr; if (x.spi) spi_bus_free(SPI2_HOST); }
  for (auto p : {P_CMD, P_D0, P_CLK}) gpio_reset_pin(p);
  { std::lock_guard<std::mutex> l(x.mu); x.ids.clear(); x.gen++; }
  x.st = 0; x.total_mb = x.free_mb = 0;
}
inline void mount() {
  State &x = s();
  if (x.card) return;
  x.tried = millis() | 1;
  esp_vfs_fat_mount_config_t mc{}; mc.format_if_mount_failed = false; mc.max_files = 2;
  spi_bus_config_t bus{}; bus.mosi_io_num = P_CMD; bus.miso_io_num = P_D0; bus.sclk_io_num = P_CLK;
  bus.quadwp_io_num = bus.quadhd_io_num = -1; bus.max_transfer_sz = 4096;
  esp_err_t e = spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_CH_AUTO);
  if (e == ESP_OK) {
    gpio_set_pull_mode(P_D0, GPIO_PULLUP_ONLY);
    sdmmc_host_t h = SDSPI_HOST_DEFAULT(); h.slot = SPI2_HOST;
    sdspi_device_config_t d = SDSPI_DEVICE_CONFIG_DEFAULT(); d.gpio_cs = SDSPI_SLOT_NO_CS; d.host_id = SPI2_HOST;
    e = esp_vfs_fat_sdspi_mount("/sd", &h, &d, &mc, &x.card);
    x.spi = true;
    if (e != ESP_OK) { x.card = nullptr; spi_bus_free(SPI2_HOST); }
  }
  esp_err_t e1 = e;
  if (e != ESP_OK && e != ESP_FAIL) {                      // ESP_FAIL = the card answered but has no FAT32
    sdmmc_host_t h = SDMMC_HOST_DEFAULT();
    sdmmc_slot_config_t c = SDMMC_SLOT_CONFIG_DEFAULT();
    c.width = 1; c.clk = P_CLK; c.cmd = P_CMD; c.d0 = P_D0; c.d1 = c.d2 = c.d3 = GPIO_NUM_NC; c.flags |= SDMMC_SLOT_FLAG_INTERNAL_PULLUP;
    e = esp_vfs_fat_sdmmc_mount("/sd", &h, &c, &mc, &x.card);
    x.spi = false;
    if (e != ESP_OK) x.card = nullptr;
  }
  if (e != ESP_OK) {
    for (auto p : {P_CMD, P_D0, P_CLK}) gpio_reset_pin(p);
    x.st = e == ESP_FAIL ? 2 : 0;
    ESP_LOGI("sd", "no usable card (SPI: %s, 1-bit: %s)", esp_err_to_name(e1), esp_err_to_name(e));
    return;
  }
  mkdir(DIR_, 0777);
  std::vector<uint16_t> ids;
  if (DIR *d = opendir(DIR_)) {
    while (dirent *f = readdir(d)) {
      size_t n = strlen(f->d_name); int v = atoi(f->d_name);
      if (n == 9 && strcasecmp(f->d_name + 5, ".JPG") == 0 && v > 0 && v < 65536 && ids.size() < MAX_PHOTOS) ids.push_back(v);
    }
    closedir(d);
  }
  std::sort(ids.begin(), ids.end());
  space();
  ESP_LOGI("sd", "card ready (%s, %u kHz): %u MB, %u photos, stack left %u", x.spi ? "SPI" : "1-bit", (unsigned) x.card->real_freq_khz,
           (unsigned) x.total_mb.load(), (unsigned) ids.size(), (unsigned) uxTaskGetStackHighWaterMark(nullptr));
  { std::lock_guard<std::mutex> l(x.mu); x.ids.swap(ids); x.gen++; }
  x.st = 1;
}
inline void check() {                                      // after an error: was the card pulled out?
  if (s().card && sdmmc_get_status(s().card) != ESP_OK) { ESP_LOGW("sd", "card gone"); unmount(); }
}
inline uint8_t *read_now(uint32_t id, size_t &n) {         // the caller frees it
  char f[32]; path(f, sizeof(f), id); n = 0;
  if (!s().card) return nullptr;
  struct stat st; uint8_t *p = nullptr;
  int fd = open(f, O_RDONLY);
  if (fd >= 0 && fstat(fd, &st) == 0 && st.st_size > 0 && (size_t) st.st_size <= MAX_FILE) {
    uint8_t *b = (uint8_t *) heap_caps_malloc(4096, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);     // the card needs internal memory
    p = (uint8_t *) heap_caps_malloc(st.st_size, MALLOC_CAP_SPIRAM);
    while (b && p && n < (size_t) st.st_size) { int k = ::read(fd, b, 4096); if (k <= 0) break; if (n + k > (size_t) st.st_size) k = st.st_size - n; memcpy(p + n, b, k); n += k; }
    heap_caps_free(b);
    if (n != (size_t) st.st_size) { heap_caps_free(p); p = nullptr; }
  }
  if (fd >= 0) close(fd);
  if (!p) check();
  return p;
}
inline esp_err_t save_now(uint32_t &id, const uint8_t *p, size_t n) {
  State &x = s();
  if (!x.card) return ESP_ERR_NOT_FOUND;
  bool fresh = id == 0;
  { std::lock_guard<std::mutex> l(x.mu);
    if (fresh) { id = x.ids.empty() ? 1 : x.ids.back() + 1; if (x.ids.size() >= MAX_PHOTOS || id > 65535) return ESP_ERR_NO_MEM; }
    else if (!std::binary_search(x.ids.begin(), x.ids.end(), (uint16_t) id)) return ESP_ERR_INVALID_ARG; }
  if (x.free_mb < 2) return ESP_ERR_NO_MEM;
  char f[32], t[32]; path(f, sizeof(f), id); snprintf(t, sizeof(t), "%s/NEW.TMP", DIR_);
  uint8_t *b = (uint8_t *) heap_caps_malloc(4096, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
  int fd = b ? open(t, O_WRONLY | O_CREAT | O_TRUNC, 0666) : -1;
  size_t i = 0;
  while (fd >= 0 && i < n) { size_t k = std::min<size_t>(4096, n - i); memcpy(b, p + i, k); if (write(fd, b, k) != (int) k) break; i += k; }
  bool ok = fd >= 0 && i == n && fsync(fd) == 0;
  if (fd >= 0) ok = close(fd) == 0 && ok;
  heap_caps_free(b);
  if (ok) { if (!fresh) unlink(f); ok = rename(t, f) == 0; }     // written completely first, so a power cut never leaves half a photo
  if (!ok) { unlink(t); check(); return ESP_FAIL; }
  { std::lock_guard<std::mutex> l(x.mu); if (fresh) x.ids.push_back(id); x.gen++; }
  space();
  return ESP_OK;
}
inline esp_err_t remove_now(uint32_t id) {                 // 0 = all of them
  State &x = s();
  if (!x.card) return ESP_ERR_NOT_FOUND;
  auto ids = list(); bool ok = true;
  for (auto i : ids) if (id == 0 || i == id) {
    char f[32]; path(f, sizeof(f), i);
    if (unlink(f) != 0) { ok = false; check(); break; }
    std::lock_guard<std::mutex> l(x.mu); x.ids.erase(std::remove(x.ids.begin(), x.ids.end(), i), x.ids.end()); x.gen++;
  }
  if (x.card) space();
  return ok ? ESP_OK : ESP_FAIL;
}

// ---- the worker and its callers ----
struct Job { int op = 0; uint32_t id = 0; const uint8_t *in = nullptr; uint8_t *out = nullptr; size_t n = 0; esp_err_t r = ESP_FAIL; SemaphoreHandle_t done = nullptr; void (*fn)() = nullptr; };
enum { MOUNT, READ, SAVE, REMOVE, CALL };
inline void task(void *) {
  Job *j;
  while (true) {
    if (xQueueReceive(s().q, &j, portMAX_DELAY) != pdTRUE) continue;
    if (!s().card && (j->op == MOUNT || s().tried == 0 || millis() - s().tried > 60000UL)) mount();     // a card put in later
    switch (j->op) {
      case READ: j->out = read_now(j->id, j->n); j->r = j->out ? ESP_OK : ESP_FAIL; break;
      case SAVE: j->r = save_now(j->id, j->in, j->n); break;
      case REMOVE: j->r = remove_now(j->id); break;
      case CALL: j->fn(); break;
      default: j->r = ESP_OK;
    }
    if (j->done) xSemaphoreGive(j->done); else delete j;
  }
}
inline bool send(Job *j) { return s().q && xQueueSend(s().q, &j, 0) == pdTRUE; }
inline bool post(void (*fn)()) { auto *j = new Job; j->op = CALL; j->fn = fn; if (send(j)) return true; delete j; return false; }
inline void probe() {                                      // look for a card, at most every 8 s
  if (s().card || (s().tried && millis() - s().tried < 8000UL)) return;
  s().tried = millis() | 1;
  auto *j = new Job; if (!send(j)) delete j;
}
inline void wait(Job &j) { j.done = xSemaphoreCreateBinary(); if (j.done && send(&j)) xSemaphoreTake(j.done, portMAX_DELAY); if (j.done) vSemaphoreDelete(j.done); }
inline uint8_t *read(uint32_t id, size_t &n) { Job j; j.op = READ; j.id = id; wait(j); n = j.n; return j.out; }
inline esp_err_t save(uint32_t &id, const uint8_t *p, size_t n) { Job j; j.op = SAVE; j.id = id; j.in = p; j.n = n; wait(j); id = j.id; return j.r; }
inline esp_err_t remove(uint32_t id) { Job j; j.op = REMOVE; j.id = id; wait(j); return j.r; }
// v0.19.0: delete every photo without holding up the screen; 1 = busy, 2 = done, 3 = failed
inline std::atomic<int> &wiped() { static std::atomic<int> w{0}; return w; }
inline void wipe() {
  if (count() == 0) { wiped() = 2; return; }
  wiped() = 1;
  if (!post([] { wiped() = remove_now(0) == ESP_OK ? 2 : 3; })) wiped() = 3;
}
inline void begin() {
  s().q = xQueueCreate(8, sizeof(Job *));
  if (s().q && xTaskCreatePinnedToCore(task, "photos", 5120, nullptr, 1, nullptr, 0) != pdPASS) { vQueueDelete(s().q); s().q = nullptr; }
  probe();
}
inline std::string json() {
  State &x = s(); std::string o = "{\"card\":" + std::to_string(x.st.load()) + ",\"mb\":" + std::to_string(x.total_mb.load()) +
    ",\"free\":" + std::to_string(x.free_mb.load()) + ",\"ids\":[";
  bool f = true; for (auto i : list()) { if (!f) o += ','; f = false; o += std::to_string(i); }
  return o + "]}";
}
inline std::string words() {
  State &x = s(); char b[64];
  if (x.st == 2) return "Card found, but it is not FAT32";
  if (x.st != 1) return "None";
  snprintf(b, sizeof(b), "%.1f GB, %u photos", x.total_mb / 1024.0f, (unsigned) count());
  return b;
}
}  // namespace nusd
