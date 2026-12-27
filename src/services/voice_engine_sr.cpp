// "Hi, ESP" wake word engine. See include/os/voice_engine_sr.h.
#include "os/voice_engine_sr.h"
#include "os/os_util.h"
#include <string.h>
#include <math.h>

#define CLIP_SAMPLES   ((size_t)16000 * OS_CFG_VOICE_CLIP_MS / 1000)
#define MIC_STALL_MS   1000u

int OsWakeStats::rms() const {
  if (!samples) return 0;
  double mean = (double)sum / samples, var = (double)sumSq / samples - mean * mean;
  return (int)(sqrt(var > 0 ? var : 0) + 0.5);
}

bool OsVoiceEngineSr::available() {
#if OS_CFG_VOICE_NEED_ENROLL
  if (!_verifier || !_verifier->enrolled()) return false;
#endif
  return _hw.micPresent() && _hw.modelOk();
}

void OsVoiceEngineSr::startListening(uint32_t windowMs) {
  OsLock l(_mx);
  ++_gen; _want = true; _result = 0; _window = windowMs; _t0 = os_millis();
  if (_alive) return;                                    // the running worker picks up the new request
  _alive = true;
  if (!_hw.spawn(&OsVoiceEngineSr::entry, this)) { _alive = false; _want = false; _result = -1; }
}

int  OsVoiceEngineSr::poll()      { OsLock l(_mx); return _result; }
bool OsVoiceEngineSr::listening() { OsLock l(_mx); return _micOpen && _want; }
bool OsVoiceEngineSr::busy()      { OsLock l(_mx); return _alive; }

void OsVoiceEngineSr::stop() {
  { OsLock l(_mx); ++_gen; _want = false; _result = -1; }
  for (int i = 0; i < 40; i++) {                         // bounded: at most ~200 ms
    { OsLock l(_mx); if (!_micOpen) return; }
    _hw.nap(5);
  }
}

bool OsVoiceEngineSr::cancelled(uint32_t gen) { OsLock l(_mx); return gen != _gen; }
void OsVoiceEngineSr::finish(uint32_t gen, int result) {
  OsLock l(_mx);
  if (gen != _gen) return;
  _result = result; _want = false;
  os_logf("[voice] result: %s", result == 1 ? "ACCEPTED" : "rejected or window over");
}

void OsVoiceEngineSr::run() {
  for (;;) {
    uint32_t gen, t0, window;
    {
      OsLock l(_mx);
      if (!_want) { _alive = false; return; }
      gen = _gen; t0 = _t0; window = _window;
    }
    session(gen, t0, window);
  }
}

// One listening window. Everything it allocates is wiped and freed before the result is published,
// so the mic is already off when poll() first returns 1.
void OsVoiceEngineSr::session(uint32_t gen, uint32_t t0, uint32_t windowMs) {
  int result = -1;
  int16_t *frame = nullptr, *ring = nullptr, *clip = nullptr;
  size_t n = 0, head = 0, filled = 0, have = 0;
  bool detected = false;

  auto closeMic = [&] {
    OsLock l(_mx);
    if (_micOpen) { _hw.micClose(); _micOpen = false; }
  };

  do {
    if (!_hw.modelOk()) { os_logf("[voice] no valid model in the 'model' partition"); break; }
    if (!_hw.load())    { os_logf("[voice] wake word engine failed to load"); break; }
    n = _hw.frameSamples();
    if (!n) break;
    frame = (int16_t*)os_alloc_bulk(n * 2);
    ring  = (int16_t*)os_alloc_bulk(CLIP_SAMPLES * 2);
    clip  = (int16_t*)os_alloc_bulk(CLIP_SAMPLES * 2);
    if (!frame || !ring || !clip) { os_logf("[voice] out of memory"); break; }
    {
      OsLock l(_mx);
      if (gen != _gen) break;                            // stopped while loading: never open the mic
      _micOpen = _hw.micOpen();
      if (!_micOpen) { os_logf("[voice] microphone failed to start"); break; }
    }
    os_logf("[voice] listening (loaded in %u ms)", (unsigned)(os_millis() - t0));
#if OS_CFG_VOICE_DIAG
    OsWakeStats st;
    const uint32_t opened = os_millis();
#endif

    uint32_t lastAudio = os_millis();
    while (!cancelled(gen) && (uint32_t)(os_millis() - t0) < windowMs) {
      int got = _hw.micRead(frame + have, (int)(n - have));
      if (got < 0) { os_logf("[voice] microphone read error"); break; }
      if (got == 0) {
        if ((uint32_t)(os_millis() - lastAudio) > MIC_STALL_MS) { os_logf("[voice] microphone delivers no audio"); break; }
        _hw.nap(5);
        continue;
      }
      lastAudio = os_millis();
      for (int i = 0; i < got; i++) {
        ring[head] = frame[have + i];
        head = (head + 1) % CLIP_SAMPLES;
        if (filled < CLIP_SAMPLES) filled++;
      }
#if OS_CFG_VOICE_DIAG
      st.add(frame + have, got);
#endif
      have += (size_t)got;
      if (have < n) continue;
      have = 0;
#if OS_CFG_VOICE_DIAG
      const uint32_t before = os_millis();
#endif
      int d = _hw.detect(frame);
#if OS_CFG_VOICE_DIAG
      if (os_millis() - before > st.maxDetectMs) st.maxDetectMs = os_millis() - before;
#endif
      if (d < 0) { os_logf("[voice] detector error"); break; }
      if (d == 1) { detected = true; break; }
    }
#if OS_CFG_VOICE_DIAG
    os_logf("[voicediag] mic open %u ms, audio received %u ms, peak %d, rms %d, slowest detect %u ms",
            (unsigned)(os_millis() - opened), (unsigned)st.audioMs(), st.peak, st.rms(), (unsigned)st.maxDetectMs);
#endif
    closeMic();

    if (!detected || cancelled(gen)) break;
    os_logf("[voice] wake word detected after %u ms", (unsigned)(os_millis() - t0));
    if (_verifier && _verifier->enrolled()) {
      size_t start = (head + CLIP_SAMPLES - filled) % CLIP_SAMPLES;
      for (size_t i = 0; i < filled; i++) clip[i] = ring[(start + i) % CLIP_SAMPLES];
      float s = _verifier->score(clip, filled), th = _verifier->threshold();
      os_logf("[voice] speaker score %.3f, threshold %.3f", (double)s, (double)th);
      if (!(s >= th)) break;                             // also rejects NaN
    }
    result = 1;
  } while (false);

  closeMic();
  _hw.unload();
  if (frame) { os_secure_zero(frame, n * 2); os_free_bulk(frame); }
  if (ring)  { os_secure_zero(ring, CLIP_SAMPLES * 2); os_free_bulk(ring); }
  if (clip)  { os_secure_zero(clip, CLIP_SAMPLES * 2); os_free_bulk(clip); }
  finish(gen, result);
}

// ═══════════════════════════════════════════════════════════════════════════════
//  Device backend: ESP-SR AFE + WakeNet9, ES7210 MIC1.
// ═══════════════════════════════════════════════════════════════════════════════
#if OS_DEVICE
#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <esp_partition.h>
#include <esp_heap_caps.h>
#include <esp_pm.h>
#include <mbedtls/sha256.h>
#include <math.h>
#include "audio_manager.h"
#include "board_config.h"
#include "board_i2c.h"
#include "os/voice_model_id.h"
#include "ux_port.h"

#if __has_include("esp_afe_sr_models.h")
#define OS_HAVE_ESP_SR 1
#include "esp_afe_sr_models.h"
#include "esp_afe_sr_iface.h"
#include "esp_wn_models.h"
#include "model_path.h"
#else
#define OS_HAVE_ESP_SR 0
#warning "components/esp-sr is missing: run tools/voice/fetch_esp_sr.py, or the wake word is unavailable"
#endif

namespace {
class SrBackend : public OsWakeBackend {
public:
  bool modelOk() override {
#if OS_HAVE_ESP_SR
    if (_model < 0) _model = checkModel() ? 1 : 0;
    return _model == 1;
#else
    return false;
#endif
  }
  bool micPresent() override {
    if (_mic < 0) { boardI2cBegin(); _mic = i2cProbe(ES7210_I2C_ADDR) ? 1 : 0; }
    return _mic == 1;
  }
  bool spawn(void (*fn)(void*), void* arg) override {
    _fn = fn; _arg = arg;
    // core 0: the UI loop runs on core 1
    return xTaskCreatePinnedToCore(&SrBackend::trampoline, "os_wake", 12288, this, 4, nullptr, 0) == pdPASS;
  }
  void nap(uint32_t ms) override { vTaskDelay(pdMS_TO_TICKS(ms)); }

  bool micOpen() override {
    audioListenHold(true);                               // waits for a tone in progress, mutes new ones
    if (!_pm) esp_pm_lock_create(ESP_PM_CPU_FREQ_MAX, 0, "wake", &_pm);
    if (!os_mic_hw_init(16000)) { audioListenHold(false); return false; }
    if (_pm) { esp_pm_lock_acquire(_pm); _pmHeld = true; }
    return true;
  }
  int micRead(int16_t* out, int maxSamples) override { return os_mic_hw_read(out, maxSamples, 50); }
  void micClose() override {
    os_mic_hw_deinit();
    if (_pmHeld) { esp_pm_lock_release(_pm); _pmHeld = false; }
    audioListenHold(false);
  }

#if OS_HAVE_ESP_SR
  bool load() override {
    ux_port_low_ram(true);                             // about 26 KB from the screen's draw buffers
    size_t internal = heap_caps_get_free_size(MALLOC_CAP_INTERNAL), psram = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
    os_logf("[voice] before load: %u B internal free, largest block %u B", (unsigned)internal,
            (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
    const void* root = nullptr;
    if (esp_partition_mmap(_part, 0, OS_VOICE_MODEL_BYTES, ESP_PARTITION_MMAP_DATA, &root, &_map) != ESP_OK) return false;
    _mapped = true;
    _models = srmodel_load(root);
    if (!_models) return false;
    afe_config_t* cfg = afe_config_init("M", _models, AFE_TYPE_SR, AFE_MODE_LOW_COST);
    if (!cfg) return false;
    cfg->aec_init = false;                               // no playback while listening
    cfg->se_init = false;                                // one microphone
    cfg->vad_init = false;
    cfg->memory_alloc_mode = AFE_MEMORY_ALLOC_MORE_PSRAM;
    if (cfg->wakenet_init && cfg->wakenet_model_name) {
      _afe = esp_afe_handle_from_config(cfg);
      if (_afe) _data = _afe->create_from_config(cfg);
    }
    afe_config_free(cfg);
    if (!_data) return false;
    _feed = _afe->get_feed_chunksize(_data);
    _fetch = _afe->get_fetch_chunksize(_data);
    _pending = 0;
    os_logf("[voice] engine uses %u B internal, %u B PSRAM; feed %d, fetch %d",
            (unsigned)(internal - heap_caps_get_free_size(MALLOC_CAP_INTERNAL)),
            (unsigned)(psram - heap_caps_get_free_size(MALLOC_CAP_SPIRAM)), _feed, _fetch);
    return _feed > 0 && _fetch > 0;
  }
  void unload() override {
    if (_data) { _afe->destroy(_data); _data = nullptr; }
    if (_models) { esp_srmodel_deinit(_models); _models = nullptr; }
    if (_mapped) { esp_partition_munmap(_map); _mapped = false; }
    ux_port_low_ram(false);
  }
  size_t frameSamples() override { return (size_t)_feed; }
  int detect(const int16_t* frame) override {
    if (_afe->feed(_data, frame) < 0) return -1;
    for (_pending += _feed; _pending >= _fetch; _pending -= _fetch) {
      afe_fetch_result_t* r = _afe->fetch_with_delay(_data, pdMS_TO_TICKS(20));
      if (r && r->ret_value != ESP_FAIL && r->wakeup_state == WAKENET_DETECTED) return 1;
    }
    return 0;
  }
#else
  bool load() override { return false; }
  void unload() override {}
  size_t frameSamples() override { return 0; }
  int detect(const int16_t*) override { return -1; }
#endif

private:
  static void trampoline(void* p) {
    SrBackend* b = (SrBackend*)p;
    b->_fn(b->_arg);
    os_logf("[voice] worker done, stack left %u B", (unsigned)uxTaskGetStackHighWaterMark(nullptr));
    vTaskDelete(nullptr);
  }
#if OS_HAVE_ESP_SR
  // Size + SHA-256 of the pinned image. Erased, damaged or different content is never handed to esp-sr.
  bool checkModel() {
    _part = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, "model");
    if (!_part || _part->size < OS_VOICE_MODEL_BYTES) return false;
    const size_t CHUNK = 4096;
    uint8_t* buf = (uint8_t*)heap_caps_malloc(CHUNK, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!buf) return false;
    mbedtls_sha256_context sha; mbedtls_sha256_init(&sha);
    bool ok = mbedtls_sha256_starts(&sha, 0) == 0;
    for (size_t off = 0; ok && off < OS_VOICE_MODEL_BYTES; off += CHUNK) {
      size_t n = OS_VOICE_MODEL_BYTES - off < CHUNK ? OS_VOICE_MODEL_BYTES - off : CHUNK;
      ok = esp_partition_read(_part, off, buf, n) == ESP_OK && mbedtls_sha256_update(&sha, buf, n) == 0;
    }
    uint8_t digest[32];
    ok = ok && mbedtls_sha256_finish(&sha, digest) == 0 && memcmp(digest, OS_VOICE_MODEL_SHA256, 32) == 0;
    mbedtls_sha256_free(&sha);
    heap_caps_free(buf);
    if (!ok) os_logf("[voice] model partition is empty or does not match " OS_VOICE_MODEL_NAME);
    return ok;
  }
  const esp_partition_t* _part = nullptr;
  esp_partition_mmap_handle_t _map = 0; bool _mapped = false;
  srmodel_list_t* _models = nullptr;
  const esp_afe_sr_iface_t* _afe = nullptr;
  esp_afe_sr_data_t* _data = nullptr;
  int _feed = 0, _fetch = 0, _pending = 0, _model = -1;
#endif
  int _mic = -1;
  esp_pm_lock_handle_t _pm = nullptr; bool _pmHeld = false;
  void (*_fn)(void*) = nullptr; void* _arg = nullptr;
};
}  // namespace

OsVoiceEngineSr* os_voice_engine() {
  static SrBackend backend;
  static OsVoiceEngineSr engine(backend);
  return &engine;
}

void os_voice_mic_test() {
  if (!os_mic_hw_init(16000)) { os_logf("[mictest] FAILED: ES7210 missing, audio not started, or mic in use"); return; }
  audioListenHold(true);
  os_logf("[mictest] recording 3 s, speak now");
  int16_t st[256 * 2];
  int peak[2] = {0, 0}; double sum[2] = {0, 0}, sq[2] = {0, 0}; uint32_t frames = 0;
  uint32_t t0 = millis();
  while (frames < 3 * 16000 && millis() - t0 < 5000) {
    int n = os_mic_hw_read_stereo(st, 256, 100);
    if (n < 0) break;
    for (int i = 0; i < n; i++, frames++)
      for (int c = 0; c < 2; c++) {
        int v = st[2 * i + c], a = v < 0 ? -v : v;
        if (a > peak[c]) peak[c] = a;
        sum[c] += v; sq[c] += (double)v * v;
      }
  }
  os_mic_hw_deinit();
  audioListenHold(false);
  os_secure_zero(st, sizeof st);
  os_logf("[mictest] %u frames in %u ms", (unsigned)frames, (unsigned)(millis() - t0));
  for (int c = 0; c < 2 && frames; c++) {
    double mean = sum[c] / frames, var = sq[c] / frames - mean * mean;
    os_logf("[mictest] %s peak=%d rms=%.1f dc=%.1f", c ? "right(MIC2)" : "left(MIC1) ", peak[c], sqrt(var > 0 ? var : 0), mean);
  }
}
#endif
