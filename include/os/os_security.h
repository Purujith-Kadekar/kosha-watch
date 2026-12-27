#pragma once
// ═══════════════════════════════════════════════════════════════════════════════
//  os_security.h — DEVICE lock (separate from the vault's own key; neither unlocks the other).
//
//  Honest model: the gesture and the voice step are CONVENIENCE gates (anyone can swipe, and WakeNet is
//  speaker-independent). The device PIN is the only secret, so:
//    * 6 digits, PBKDF2-HMAC-SHA256 (salted, OS_CFG_PIN_KDF_ITERS rounds),
//    * the failure counter is persisted BEFORE the comparison (pulling power mid-check cannot dodge a count),
//    * escalating lockout survives reboots (absolute UTC deadline when the RTC is valid, full penalty otherwise),
//    * the lockout/hash only resist OFFLINE attacks if flash encryption is on — see docs/SECURITY.md.
// ═══════════════════════════════════════════════════════════════════════════════
#include <stdint.h>
#include <atomic>
#include "os/os_config.h"

enum class OsPinStatus : uint8_t { Ok, Wrong, Locked, NotSet, BadFormat, StorageError };
struct OsPinResult { OsPinStatus status = OsPinStatus::NotSet; uint32_t lockMs = 0; int fails = 0; };

class OsSecurity {
public:
  // Default = the device PIN. The voice-unlock recovery code is a second instance with its own record and lockout.
  explicit OsSecurity(const char* key = "pin", int len = OS_CFG_PIN_LEN) : _key(key), _len(len) {}
  bool usable() const { return _set && !_corrupt; }
  OsPinStatus replace(const char* code);          // set or overwrite WITHOUT the old one: caller must have authenticated
  void wipe() { wipeForTest(); }
  bool begin();                                   // load the record (call after storage is up)
  bool pinSet() const { return _set || _corrupt; }   // a damaged record still counts: never offer "set a new PIN"
  OsPinStatus setInitialPin(const char* pin);     // first-run only (no PIN stored yet)
  OsPinStatus changePin(const char* oldPin, const char* newPin);
  OsPinResult verify(const char* pin);
  uint32_t lockoutRemainingMs() const;
  int  failCount() const { return _fails; }
  bool unlocked() const { return _unlocked; }
  void markUnlocked();
  void lockNow();
  static bool formatOk(const char* pin, int len = OS_CFG_PIN_LEN);   // exactly `len` ASCII digits
  static uint32_t penaltySeconds(int fails);      // escalation table
  void wipeForTest();                             // removes the record (tests / factory reset)
private:
  const char* _key; int _len;
  bool save();
  bool deriveHash(const char* pin, const uint8_t* salt, uint32_t iters, uint8_t out[32]);
  bool _set = false, _corrupt = false;
  std::atomic<bool> _unlocked{false};                        // read by the loop and Bluetooth tasks
  uint32_t _iters = OS_CFG_PIN_KDF_ITERS;
  uint8_t _salt[16] = {0}, _hash[32] = {0};
  uint16_t _fails = 0;
  uint32_t _lockUntilUtc = 0, _penaltyS = 0;
  uint32_t _lockUntilMs = 0; mutable bool _lockedActive = false;   // in-RAM deadline on the uptime clock
};
extern OsSecurity osSecurity;
extern OsSecurity osRecovery;    // recovery code (only used with voice unlock)
