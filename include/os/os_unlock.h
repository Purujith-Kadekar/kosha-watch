#pragma once
// os_unlock.h — the unlock chain: [gesture] -> PIN -> [voice | recovery code]. UI-free and host-tested.
//   The gesture (swipe-up / double-tap / BOOT) starts the chain. With voice unlock ON the watch is NOT unlocked by
//   the PIN alone: it is marked unlocked only after the voice step or the recovery code. Nothing skips that step.
#include <stdint.h>
#include "os/os_security.h"
#include "os/os_speaker.h"

#ifndef OS_CFG_VOICE_WINDOW_MS
#define OS_CFG_VOICE_WINDOW_MS 8000
#endif

// Implemented on device by the ESP-SR port; faked in tests.
struct OsVoiceEngine {
  virtual ~OsVoiceEngine() {}
  virtual bool available() = 0;             // models present, mic OK, (if required) voice enrolled
  virtual void startListening(uint32_t windowMs) = 0;   // returns at once; work runs in its own task
  virtual int  poll() = 0;                  // 0 = listening, 1 = accepted, -1 = rejected or window over
  virtual bool listening() { return true; }   // false while the model is still loading: do not speak yet
  virtual void stop() = 0;                  // mic off, buffers freed; safe to call at any time
};

enum class OsUnlockStep : uint8_t { Idle, Pin, Voice, Recovery, Accepted, Done, Aborted };
enum class OsListen : uint8_t { Listening, Rejected, TimedOut, Unavailable };   // meaningful in the Voice step

class OsUnlockChain {
public:
  void setVoiceEngine(OsVoiceEngine* v) { _voice = v; }
  void setSpeakerVerifier(OsSpeakerVerifier* s) { _spk = s; }
  OsVoiceEngine* engine() const { return _voice; }
  OsSpeakerVerifier* speaker() const { return _spk; }
  void begin();                              // user gesture seen
  OsPinResult submitPin(const char* pin);    // only meaningful in the Pin step
  void tick(uint32_t nowMs);                 // advances the voice window
  bool retry();                              // listen again after Rejected / TimedOut, while tries remain
  void useRecovery();                        // Voice -> Recovery (mic off)
  OsPinResult submitRecovery(const char* code);   // only meaningful in the Recovery step
  void finish();                             // Accepted -> unlocked
  void abort();                              // cancel, PWR, screen off, lock: mic off, stays locked
  OsUnlockStep step() const { return _step; }
  OsListen listen() const { return _listen; }
  int triesLeft() const;
  uint32_t remainingMs(uint32_t nowMs) const;
  uint32_t generation() const { return _gen; }    // changes on begin(): lets a dying page know it is stale
private:
  bool voiceReady() const;
  void startVoice();
  void stopMic() { if (_voice) _voice->stop(); }
  OsVoiceEngine* _voice = nullptr;
  OsSpeakerVerifier* _spk = nullptr;
  OsUnlockStep _step = OsUnlockStep::Idle;
  OsListen _listen = OsListen::Listening;
  int _tries = 0;
  uint32_t _t0 = 0, _gen = 0;
};
extern OsUnlockChain unlockChain;

// ---- persisted voice-unlock setting (meaningful only with OS_CFG_UNLOCK_VOICE=1) ----
bool os_vu_required();                       // the voice step is ON (a damaged record counts as ON)
int  os_vu_practice();                       // successful practice unlocks since the last enrolment
bool os_vu_practice_passed();                // count one more
bool os_vu_can_enable(OsVoiceEngine* v, OsSpeakerVerifier* s);
bool os_vu_set_required(bool on, OsVoiceEngine* v, OsSpeakerVerifier* s);   // on=true is refused until set up
bool os_vu_reset();                          // voice OFF, practice count 0 (before re-enrolling)
bool os_vu_delete(OsSpeakerVerifier* s);     // voice OFF, voiceprint and recovery code erased
