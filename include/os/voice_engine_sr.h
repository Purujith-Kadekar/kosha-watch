#pragma once
// voice_engine_sr.h -- "Hi, ESP" OsVoiceEngine. The state logic is portable (host-tested with a fake backend);
// the ESP-SR / ES7210 backend is at the bottom of src/services/voice_engine_sr.cpp.
#include <stdint.h>
#include <stddef.h>
#include "os/os_unlock.h"
#include "os/os_speaker.h"
#include "os/os_port.h"

#ifndef OS_CFG_VOICE_NEED_ENROLL
#define OS_CFG_VOICE_NEED_ENROLL 0     // 1 = engine unavailable until the owner's voice is enrolled
#endif
#ifndef OS_CFG_VOICE_CLIP_MS
#define OS_CFG_VOICE_CLIP_MS 1800      // raw mic audio, ending at the detection, handed to the speaker check
#endif
#ifndef OS_CFG_VOICE_DIAG
#define OS_CFG_VOICE_DIAG 0            // 1 = serial commands MICTEST and WAKETEST
#endif

// What one listening window actually received (printed by OS_CFG_VOICE_DIAG builds; holds no audio).
struct OsWakeStats {
  uint64_t sumSq = 0; int64_t sum = 0; uint32_t samples = 0, maxDetectMs = 0; int peak = 0;
  void add(const int16_t* p, int n) {
    for (int i = 0; i < n; i++) {
      int v = p[i], a = v < 0 ? -v : v;
      if (a > peak) peak = a;
      sum += v; sumSq += (uint64_t)((int64_t)v * v);
    }
    samples += (uint32_t)n;
  }
  int rms() const;                                               // DC removed
  uint32_t audioMs() const { return samples / 16; }              // 16 kHz
};

// Everything the engine needs from the platform. load/unload/mic*/detect run on the worker task only.
struct OsWakeBackend {
  virtual ~OsWakeBackend() {}
  virtual bool modelOk() = 0;                        // model partition holds the expected image (cached)
  virtual bool micPresent() = 0;
  virtual bool spawn(void (*fn)(void*), void* arg) = 0;
  virtual bool load() = 0;                           // create AFE + WakeNet
  virtual void unload() = 0;                         // safe after a failed or partial load()
  virtual size_t frameSamples() = 0;                 // valid after load()
  virtual bool micOpen() = 0;
  virtual int  micRead(int16_t* out, int maxSamples) = 0;   // blocks briefly; -1 = error
  virtual void micClose() = 0;
  virtual int  detect(const int16_t* frame) = 0;     // 1 = wake word, 0 = not yet, -1 = error
  virtual void nap(uint32_t ms) = 0;
};

class OsVoiceEngineSr : public OsVoiceEngine {
public:
  explicit OsVoiceEngineSr(OsWakeBackend& hw) : _hw(hw), _mx(os_mutex_new()) {}
  void setVerifier(OsSpeakerVerifier* v) { _verifier = v; }

  bool available() override;
  void startListening(uint32_t windowMs) override;
  int  poll() override;
  void stop() override;                  // mic is off on return; the worker then frees its buffers
  bool listening() override;             // model loaded and mic open: time to show "Say Hi ESP"
  bool busy();                           // worker task still alive
private:
  static void entry(void* self) { static_cast<OsVoiceEngineSr*>(self)->run(); }
  void run();
  void session(uint32_t gen, uint32_t t0, uint32_t windowMs);
  bool cancelled(uint32_t gen);
  void finish(uint32_t gen, int result);

  OsWakeBackend& _hw;
  OsMutex* _mx;
  OsSpeakerVerifier* _verifier = nullptr;
  uint32_t _gen = 0, _t0 = 0, _window = 0;
  int _result = -1;
  bool _want = false, _alive = false, _micOpen = false;
};

#if OS_DEVICE
OsVoiceEngineSr* os_voice_engine();                    // the device instance
extern "C" {
bool os_mic_hw_init(uint32_t sampleRate);              // false if the mic is already in use
int  os_mic_hw_read(int16_t* out, int maxSamples, uint32_t timeoutMs);        // MIC1, mono
int  os_mic_hw_read_stereo(int16_t* out, int maxFrames, uint32_t timeoutMs);  // interleaved MIC1/MIC2
void os_mic_hw_deinit();
}
void os_voice_mic_test();                              // records 3 s, prints peak and RMS (blocks ~3 s)
#endif
