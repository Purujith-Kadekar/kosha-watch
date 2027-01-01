#pragma once
// os_radio.h — the only owner of "is the BLE stack up". AP and Dashboard take the radio with acquire() and give it
// back with release() on EVERY exit and failure path; the restore is retried until it works.
// All calls from the loop task. tick() is driven by BleKeyboardManager::update().
#include <stdint.h>

struct OsRadioBle {
  virtual ~OsRadioBle() {}
  virtual bool isRunning() const = 0;
  virtual void end() = 0;                  // may give up and leave the stack running
  virtual bool resume() = 0;               // asynchronous; false = could not even start
  virtual bool resumeBusy() const = 0;
  virtual void setDiscoverable(bool on) = 0;
};

enum class OsRadioUser : uint8_t { Ap = 1, Dashboard = 2 };

class OsRadio {
public:
  void bind(OsRadioBle* b) { _b = b; }
  bool acquire(OsRadioUser u);             // true = the BLE stack is down
  void release(OsRadioUser u);             // safe to call when not held
  bool setBluetooth(bool on);              // user toggle; false while AP / Dashboard holds the radio
  void tick(uint32_t nowMs);
  bool held() const { return _holders != 0; }
  bool wanted() const { return _on; }
  bool restorePending() const { return _restore; }
  // For the UI: a start-up is under way. False again after two failed attempts, although retries go on.
  bool starting() const { return _restore && _tries < 2; }
  bool takeFailure() { bool f = _failed; _failed = false; return f; }   // one report per restore that failed

private:
  static const uint32_t SETTLE_MS = 1000, RETRY_MAX_MS = 30000;
  static const uint32_t OFF_STOP_MS = 15000;   // off this long = stop the stack (not on every quick toggle)
  bool     _offArmed = false;
  uint32_t _offAt = 0;
  void schedule();
  OsRadioBle* _b = nullptr;
  uint8_t  _holders = 0, _tries = 0;
  bool     _on = true, _restore = false, _armed = false, _failed = false;
  uint32_t _due = 0, _delay = SETTLE_MS;
};
extern OsRadio osRadio;
