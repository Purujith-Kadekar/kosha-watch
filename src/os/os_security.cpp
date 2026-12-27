#include "os/os_security.h"
#include "os/os_util.h"
#include "os/os_storage.h"
#include "os/os_port.h"
#include "os/os_events.h"
#include <string.h>
#include <string>

#define PIN_KEY_NS  "osdev"
OsSecurity osSecurity;
OsSecurity osRecovery("recovery", OS_CFG_RECOVERY_LEN);

struct __attribute__((packed)) Rec {
  char magic[4];        // "OSP1"
  uint32_t iters;
  uint8_t salt[16];
  uint8_t hash[32];
  uint16_t fails;
  uint32_t lockUntilUtc;
  uint32_t penaltyS;
};

bool OsSecurity::formatOk(const char* p, int len) {
  if (!p || (int)strlen(p) != len) return false;
  for (const char* c = p; *c; c++) if (*c < '0' || *c > '9') return false;
  return true;
}
uint32_t OsSecurity::penaltySeconds(int f) {
  if (f < 5) return 0;
  if (f == 5) return 30;
  if (f == 6) return 60;
  if (f == 7) return 300;
  if (f == 8) return 900;
  if (f < 12) return 3600;
  return 86400;
}
bool OsSecurity::deriveHash(const char* pin, const uint8_t* salt, uint32_t it, uint8_t out[32]) {
  os_pbkdf2_sha256((const uint8_t*)pin, strlen(pin), salt, 16, it, out, 32);
  return true;
}
bool OsSecurity::save() {
  Rec r; memcpy(r.magic, "OSP1", 4); r.iters = _iters; memcpy(r.salt, _salt, 16); memcpy(r.hash, _hash, 32);
  r.fails = _fails; r.lockUntilUtc = _lockUntilUtc; r.penaltyS = _penaltyS;
  bool ok = os_kv_set(PIN_KEY_NS, _key, &r, sizeof r);
  os_secure_zero(&r, sizeof r);                               // salt + hash would allow offline guessing
  return ok;
}
bool OsSecurity::begin() {
  Rec r;
  _set = false; _corrupt = false; _fails = 0; _lockUntilUtc = 0; _penaltyS = 0; _lockedActive = false;
  int n = os_kv_get(PIN_KEY_NS, _key, &r, sizeof r);
  if (n != (int)sizeof r || memcmp(r.magic, "OSP1", 4) != 0 || r.iters < 1000 || r.iters > 1000000) {
    _corrupt = os_fs_exists((std::string("kv/" PIN_KEY_NS "/") + _key).c_str());    // no file = first run; a bad file fails closed
    os_secure_zero(&r, sizeof r);
    return false;
  }
  _iters = r.iters; memcpy(_salt, r.salt, 16); memcpy(_hash, r.hash, 32);
  _fails = r.fails; _lockUntilUtc = r.lockUntilUtc; _penaltyS = r.penaltyS; _set = true;
  os_secure_zero(&r, sizeof r);
  if (_lockUntilUtc || (_fails >= 5 && _penaltyS)) {
    int64_t utc = os_utc_now(); uint32_t remainS;
    if (utc >= 1704067200 && _lockUntilUtc) remainS = (int64_t)_lockUntilUtc > utc ? (uint32_t)(_lockUntilUtc - utc) : 0;
    else remainS = _penaltyS;                                  // RTC unusable after reboot: full penalty again (cannot be shortened by rebooting)
    if (remainS > _penaltyS) remainS = _penaltyS;              // an RTC set backwards must not extend it (or overflow the ms timer)
    if (remainS) { _lockedActive = true; _lockUntilMs = os_millis() + remainS * 1000u; }
  }
  return true;
}
void OsSecurity::wipeForTest() { os_kv_del(PIN_KEY_NS, _key); _set = false; _corrupt = false; _fails = 0; _unlocked = false; _lockedActive = false; }

OsPinStatus OsSecurity::setInitialPin(const char* pin) {
  if (_corrupt) return OsPinStatus::StorageError;
  if (_set) return OsPinStatus::Wrong;
  if (!formatOk(pin, _len)) return OsPinStatus::BadFormat;
  os_random_bytes(_salt, 16);
  _iters = OS_CFG_PIN_KDF_ITERS;
  deriveHash(pin, _salt, _iters, _hash);
  _fails = 0; _lockUntilUtc = 0; _penaltyS = 0;
  if (!save()) return OsPinStatus::StorageError;
  _set = true; return OsPinStatus::Ok;
}
OsPinStatus OsSecurity::replace(const char* code) {
  if (!formatOk(code, _len)) return OsPinStatus::BadFormat;
  bool set = _set, corrupt = _corrupt; uint16_t fails = _fails; uint32_t until = _lockUntilUtc, pen = _penaltyS;
  uint8_t salt[16], hash[32]; memcpy(salt, _salt, 16); memcpy(hash, _hash, 32);
  _set = false; _corrupt = false;
  OsPinStatus st = setInitialPin(code);
  if (st == OsPinStatus::Ok) _lockedActive = false;
  else { _set = set; _corrupt = corrupt; _fails = fails; _lockUntilUtc = until; _penaltyS = pen; memcpy(_salt, salt, 16); memcpy(_hash, hash, 32); }
  os_secure_zero(salt, sizeof salt); os_secure_zero(hash, sizeof hash);
  return st;
}
uint32_t OsSecurity::lockoutRemainingMs() const {
  if (!_lockedActive) return 0;
  int32_t d = (int32_t)(_lockUntilMs - os_millis());
  if (d <= 0) { _lockedActive = false; return 0; }             // forget it, or millis() wrapping would revive it weeks later
  return (uint32_t)d;
}
OsPinResult OsSecurity::verify(const char* pin) {
  OsPinResult res; res.fails = _fails;
  if (!_set) { res.status = _corrupt ? OsPinStatus::StorageError : OsPinStatus::NotSet; return res; }
  if (lockoutRemainingMs() > 0) { res.status = OsPinStatus::Locked; res.lockMs = lockoutRemainingMs(); return res; }
  _lockedActive = false;
  if (!formatOk(pin, _len)) { res.status = OsPinStatus::BadFormat; return res; }
  // 1) count the attempt FIRST and persist it; 2) compare; 3) forgive only on success.
  uint16_t prevFails = _fails; uint32_t prevUntil = _lockUntilUtc, prevPen = _penaltyS;
  _fails++;
  _penaltyS = penaltySeconds(_fails);
  int64_t utc = os_utc_now();
  _lockUntilUtc = (_penaltyS && utc >= 1704067200) ? (uint32_t)(utc + _penaltyS) : 0;
  if (!save()) { _fails = prevFails; _lockUntilUtc = prevUntil; _penaltyS = prevPen; res.status = OsPinStatus::StorageError; return res; }
  uint8_t h[32];
  deriveHash(pin, _salt, _iters, h);
  bool ok = os_ct_equal(h, _hash, 32);
  os_secure_zero(h, sizeof h);
  if (ok) {
    _fails = 0; _lockUntilUtc = 0; _penaltyS = 0; _lockedActive = false; save();
    res.status = OsPinStatus::Ok; res.fails = 0;
    return res;
  }
  res.status = OsPinStatus::Wrong; res.fails = _fails;
  if (_penaltyS) { _lockedActive = true; _lockUntilMs = os_millis() + _penaltyS * 1000u; res.lockMs = _penaltyS * 1000u; }
  return res;
}
OsPinStatus OsSecurity::changePin(const char* oldPin, const char* newPin) {
  if (!formatOk(newPin, _len)) return OsPinStatus::BadFormat;
  OsPinResult r = verify(oldPin);
  if (r.status != OsPinStatus::Ok) return r.status;
  uint8_t oldSalt[16], oldHash[32]; memcpy(oldSalt, _salt, 16); memcpy(oldHash, _hash, 32);
  os_random_bytes(_salt, 16);
  deriveHash(newPin, _salt, _iters, _hash);
  bool ok = save();
  if (!ok) { memcpy(_salt, oldSalt, 16); memcpy(_hash, oldHash, 32); }   // RAM must match what is stored
  os_secure_zero(oldSalt, sizeof oldSalt); os_secure_zero(oldHash, sizeof oldHash);
  return ok ? OsPinStatus::Ok : OsPinStatus::StorageError;
}
void OsSecurity::markUnlocked() { _unlocked = true; os_events_post(OS_EV_UNLOCKED); }
void OsSecurity::lockNow() { bool was = _unlocked.exchange(false); if (was) os_events_post(OS_EV_LOCKED); }
