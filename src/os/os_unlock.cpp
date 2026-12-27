#include "os/os_unlock.h"
#include "os/os_port.h"
#include "os/os_storage.h"
#include <string.h>

OsUnlockChain unlockChain;

void OsUnlockChain::begin() {
  if (_step == OsUnlockStep::Voice || _step == OsUnlockStep::Accepted) stopMic();   // never leave the mic listening
  _gen++; _tries = 0;
  _step = osSecurity.unlocked() ? OsUnlockStep::Done : OsUnlockStep::Pin;
}
OsPinResult OsUnlockChain::submitPin(const char* pin) {
  if (_step != OsUnlockStep::Pin) { OsPinResult r; r.status = OsPinStatus::BadFormat; return r; }
  OsPinResult r = osSecurity.verify(pin);
  if (r.status != OsPinStatus::Ok) return r;                 // a wrong PIN never starts the microphone
  if (os_vu_required()) { _tries = 0; startVoice(); }
  else { osSecurity.markUnlocked(); _step = OsUnlockStep::Done; }
  return r;
}
bool OsUnlockChain::voiceReady() const {
  // with the voiceprint check built in, a lost voiceprint must not turn this into "anyone who says the wake phrase"
  if (OS_CFG_VOICE_SPEAKER && !(_spk && _spk->enrolled())) return false;
  return _voice && _voice->available();
}
void OsUnlockChain::startVoice() {
  _step = OsUnlockStep::Voice;
  if (!voiceReady()) { stopMic(); _listen = OsListen::Unavailable; return; }
  _listen = OsListen::Listening; _tries++; _t0 = os_millis();
  _voice->startListening(OS_CFG_VOICE_WINDOW_MS);
}
void OsUnlockChain::tick(uint32_t now) {
  if (_step != OsUnlockStep::Voice || _listen != OsListen::Listening) return;
  int r = _voice->poll();
  uint32_t el = now - _t0;
  bool over = el > OS_CFG_VOICE_WINDOW_MS + 500;             // the engine gets 500 ms of grace
  if (r == 1 && !over) { stopMic(); _step = OsUnlockStep::Accepted; return; }
  if (r == 0 && !over) return;
  stopMic();
  if (!voiceReady()) _listen = OsListen::Unavailable;
  else _listen = el + 100 >= OS_CFG_VOICE_WINDOW_MS ? OsListen::TimedOut : OsListen::Rejected;
}
int OsUnlockChain::triesLeft() const { int n = OS_CFG_VOICE_TRIES - _tries; return n > 0 ? n : 0; }
uint32_t OsUnlockChain::remainingMs(uint32_t now) const {
  if (_step != OsUnlockStep::Voice || _listen != OsListen::Listening) return 0;
  uint32_t el = now - _t0;
  return el < OS_CFG_VOICE_WINDOW_MS ? OS_CFG_VOICE_WINDOW_MS - el : 0;
}
bool OsUnlockChain::retry() {
  if (_step != OsUnlockStep::Voice || (_listen != OsListen::Rejected && _listen != OsListen::TimedOut) || !triesLeft()) return false;
  startVoice(); return true;
}
void OsUnlockChain::useRecovery() {
  if (_step != OsUnlockStep::Voice) return;
  stopMic(); _step = OsUnlockStep::Recovery;
}
OsPinResult OsUnlockChain::submitRecovery(const char* code) {
  if (_step != OsUnlockStep::Recovery) { OsPinResult r; r.status = OsPinStatus::BadFormat; return r; }
  OsPinResult r = osRecovery.verify(code);
  if (r.status == OsPinStatus::Ok) { osSecurity.markUnlocked(); _step = OsUnlockStep::Done; }
  return r;
}
void OsUnlockChain::finish() {
  if (_step != OsUnlockStep::Accepted) return;
  osSecurity.markUnlocked(); _step = OsUnlockStep::Done;
}
void OsUnlockChain::abort() { stopMic(); _step = OsUnlockStep::Aborted; }

// ---- persisted setting ----
namespace {
struct VuRec { char magic[2]; uint8_t on, practice; };
VuRec vu_load() {
  VuRec r{{'V', '1'}, 0, 0};
#if OS_CFG_UNLOCK_VOICE
  VuRec in;
  if (os_kv_get("osvoice", "state", &in, sizeof in) == (int)sizeof in && memcmp(in.magic, "V1", 2) == 0) return in;
  if (os_fs_exists("kv/osvoice/state")) r.on = 1;            // damaged: fail closed (recovery code still works)
#endif
  return r;
}
bool vu_save(uint8_t on, uint8_t practice) { VuRec r{{'V', '1'}, on, practice}; return os_kv_set("osvoice", "state", &r, sizeof r); }
}
bool os_vu_required() { return vu_load().on != 0; }
int  os_vu_practice() { return vu_load().practice; }
bool os_vu_practice_passed() {
  VuRec r = vu_load();
  if (r.practice >= OS_CFG_VOICE_PRACTICE) return true;
  return vu_save(r.on, r.practice + 1);
}
bool os_vu_can_enable(OsVoiceEngine* v, OsSpeakerVerifier* s) {
  return OS_CFG_UNLOCK_VOICE && v && (!OS_CFG_VOICE_SPEAKER || (s && s->enrolled())) && v->available() && os_vu_practice() >= OS_CFG_VOICE_PRACTICE && osRecovery.usable();
}
bool os_vu_set_required(bool on, OsVoiceEngine* v, OsSpeakerVerifier* s) {
  if (on && !os_vu_can_enable(v, s)) return false;
  return vu_save(on ? 1 : 0, (uint8_t)os_vu_practice());
}
bool os_vu_reset() { return vu_save(0, 0); }
bool os_vu_delete(OsSpeakerVerifier* s) {
  if (!os_vu_reset()) return false;                          // switch the requirement off first
  if (s) s->erase();
  osRecovery.wipe();
  return true;
}
