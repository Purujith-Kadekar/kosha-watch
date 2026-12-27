// Device side of the music player:
//   "music" task  -> SD read + Helix decode (musicPlayer.pump())
//   "mus_out" task-> PSRAM PCM ring -> audio_manager (I2S -> ES8311 -> amplifier)
// The ring rides out slow card reads; the output task outranks the UI so scrolling does not starve the I2S DMA.
// Both tasks end a few seconds after playback stops, giving their internal RAM back (Dashboard mode needs it).
// The no-light-sleep lock is held only while audio is being output.
#include "os/os_psram.h"
#include "os/music_player.h"
#if OS_DEVICE && defined(OS_ENABLED) && OS_ENABLED
#include <Arduino.h>
#include <esp_pm.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <freertos/semphr.h>
#include <string.h>
#include "audio_manager.h"

MusicDecoder* os_music_helix_decoder();

namespace {
const int RING_FRAMES = 32768;                       // 0.68 s at 48 kHz, 128 KB of PSRAM
const int CHUNK = 256;                               // frames per I2S write

class I2sSink : public MusicSink {
public:
  SemaphoreHandle_t mx = xSemaphoreCreateMutex();
  int16_t* ring = nullptr;
  int head = 0, count = 0;                           // frames
  volatile bool running = false, lost = false;
  int rate = 44100;
  uint32_t lastWrite = 0;
  esp_pm_lock_handle_t pm = nullptr; bool pmHeld = false;

  void lock(bool on) {                               // always called with mx held
    if (!pm) esp_pm_lock_create(ESP_PM_NO_LIGHT_SLEEP, 0, "music", &pm);
    if (!pm || on == pmHeld) return;
    pmHeld = on;
    if (on) esp_pm_lock_acquire(pm); else esp_pm_lock_release(pm);
  }
  bool start(int r) override {
    if (!ring) ring = (int16_t*)os_alloc_bulk(RING_FRAMES * 4);
    if (!ring || !audioMediaStart((uint32_t)r)) return false;
    xSemaphoreTake(mx, portMAX_DELAY);
    rate = r; lost = false; running = true; lock(true);
    xSemaphoreGive(mx);
    return true;
  }
  int write(const int16_t* s, int frames) override {
    if (lost || !running) return -1;
    xSemaphoreTake(mx, portMAX_DELAY);
    int n = RING_FRAMES - count;
    if (n > frames) n = frames;
    for (int done = 0; done < n;) {
      int at = (head + count) % RING_FRAMES, k = n - done;
      if (k > RING_FRAMES - at) k = RING_FRAMES - at;
      memcpy(ring + 2 * at, s + 2 * done, (size_t)k * 4);
      done += k; count += k;
    }
    xSemaphoreGive(mx);
    return n;
  }
  void pause() override {
    xSemaphoreTake(mx, portMAX_DELAY);
    running = false; lock(false);
    xSemaphoreGive(mx);
    audioMediaStop();                                // no-op if the microphone already took the port
  }
  void flush() override { xSemaphoreTake(mx, portMAX_DELAY); head = count = 0; xSemaphoreGive(mx); }
  uint32_t bufferedMs() override {
    uint32_t ms = (uint32_t)((uint64_t)count * 1000 / (rate ? rate : 44100));
    if (running && millis() - lastWrite < 80) ms += 60;          // what is still in the DMA ring
    return ms;
  }
  bool blocked() override { return audioMediaBlocked(); }
  void setVolume(int pct) override { audioMediaVolume((uint8_t)pct); }

  // output task: one chunk. Returns false when there is nothing to do right now.
  bool pumpOut() {
    OS_PSRAM_BSS static int16_t chunk[CHUNK * 2];    // i2s_channel_write copies it into DMA RAM
    xSemaphoreTake(mx, portMAX_DELAY);
    int n = running ? count : 0;
    if (n > CHUNK) n = CHUNK;
    if (n > RING_FRAMES - head) n = RING_FRAMES - head;
    if (n) memcpy(chunk, ring + 2 * head, (size_t)n * 4);
    int from = head;
    xSemaphoreGive(mx);
    if (!n) return false;
    int w = audioMediaWrite(chunk, n, 20);
    xSemaphoreTake(mx, portMAX_DELAY);
    if (w < 0) { if (running) { running = false; lost = true; lock(false); } }
    else if (w > 0 && head == from && count >= w) {  // not flushed meanwhile
      head = (head + w) % RING_FRAMES; count -= w; lastWrite = millis();
    }
    xSemaphoreGive(mx);
    return w > 0;
  }
};
I2sSink sink;

SemaphoreHandle_t s_taskMx;
TaskHandle_t s_dec = nullptr, s_out = nullptr;
volatile bool s_outRun = false;

void outTask(void*) {
  while (s_outRun) if (!sink.pumpOut()) vTaskDelay(pdMS_TO_TICKS(sink.running ? 4 : 20));
  s_out = nullptr;
  vTaskDelete(nullptr);
}

void decTask(void*) {
  uint32_t idleSince = millis(), lastYield = millis();
  for (;;) {
    uint32_t wait = musicPlayer.pump();
    if (!musicPlayer.idle()) idleSince = millis();
    else if (millis() - idleSince > 5000) {
      xSemaphoreTake(s_taskMx, portMAX_DELAY);
      if (musicPlayer.idle()) {                      // re-checked under the lock kick() takes
        s_outRun = false;
        while (s_out) vTaskDelay(pdMS_TO_TICKS(5));
        s_dec = nullptr;
        xSemaphoreGive(s_taskMx);
        vTaskDelete(nullptr);
      }
      xSemaphoreGive(s_taskMx);
    }
    // wait == 0 while the ring fills: still let lower-priority tasks on this core run now and then
    if (wait) { vTaskDelay(pdMS_TO_TICKS(wait)); lastYield = millis(); }
    else if (millis() - lastYield > 40) { vTaskDelay(1); lastYield = millis(); }
  }
}

void kick() {
  xSemaphoreTake(s_taskMx, portMAX_DELAY);
  if (!s_dec) {
    s_outRun = true;
    if (xTaskCreatePinnedToCore(outTask, "mus_out", 3072, nullptr, 6, &s_out, 0) != pdPASS) s_out = nullptr;
    if (!s_out || xTaskCreatePinnedToCore(decTask, "music", 8192, nullptr, 3, &s_dec, 0) != pdPASS) {
      s_dec = nullptr; s_outRun = false;
      os_logf("[music] could not start the player tasks (internal RAM low)");
    }
  }
  xSemaphoreGive(s_taskMx);
}
}  // namespace

void os_music_device_init() {
  if (s_taskMx) return;
  s_taskMx = xSemaphoreCreateMutex();
  musicPlayer.begin(&sink, os_music_helix_decoder());
  musicPlayer.setKick(kick);
}
#endif
