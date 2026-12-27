#pragma once
// ═══════════════════════════════════════════════════════════════════════════════
//  ux_backend.h — the ONLY thing the new LVGL UI knows about the rest of the firmware.
//
//  The UI never touches VaultManager, BLE, PMU ... directly. It talks to this
//  interface, which has two implementations:
//    * UxBackendReal (firmware)  — wraps the real managers
//    * UxBackendMock (host test) — fake data, used to render screenshots of
//                                  every screen on a PC before anything is flashed
// ═══════════════════════════════════════════════════════════════════════════════
#include <stdint.h>
#include <stddef.h>

struct UxEntry {            // read-only view of one vault entry (strings may be "" but never null)
  const char* site;
  const char* user;
  const char* pass;
  const char* totp;
  uint8_t type;             // 0=login 1=card 2=identity 3=note
  bool favorite;
  bool deleted;             // in trash
  const char* url;
  const char* notes;
  const char* folder;
  const char* cardholder;
  const char* cardNumber;
  const char* exp;
  const char* cvv;
  const char* firstName;
  const char* lastName;
  const char* email;
  const char* phone;
  const char* address;
  const char* city;
  const char* state;
  const char* postal;
  const char* country;
  const char* ssn;
  const char* passport;
  const char* license;
};

enum class UxUnlock : uint8_t { Ok, Wrong, Locked, Error };
struct UxUnlockResult {
  UxUnlock status = UxUnlock::Error;
  uint32_t lockMs = 0;      // Locked: time left
  int fails = 0;            // Wrong: failed attempts so far
  const char* error = "";   // Error: short message
};

struct UxClock {
  bool valid = false;
  int hour = 0, minute = 0, second = 0;
  int day = 1, month = 1, year = 2000;
  int weekday = 0;          // 0 = Sunday
};

enum class UxBeep : int { Tick = 0, Ok = 1, Error = 2, Lock = 3 };

// Connection modes the watch can be put into (control panel + settings).
enum class UxMode : uint8_t { BLE = 0, DASHBOARD, AP };

// Battery / power summary for the control panel.
struct UxBattery { int percent; bool charging; bool usb; int voltageMv; };

class UxBackend {
public:
  virtual ~UxBackend() {}

  // status bar
  virtual UxClock now() = 0;
  virtual int  batteryPercent() = 0;
  virtual bool charging() = 0;
  virtual bool bleConnected() = 0;

  // lock screen
  virtual bool restoreMode() = 0;                   // vault file exists but no PIN stored: ask for "your vault PIN"
  virtual UxUnlockResult unlock(const char* pin) = 0;
  virtual uint32_t lockoutRemainingMs() = 0;
  virtual void lockVault() = 0;

  // vault
  virtual int  entryCount() = 0;                    // includes trashed entries
  virtual bool entryAt(int idx, UxEntry& out) = 0;
  virtual bool totpCode(const UxEntry& e, char out[8], int& secondsLeft) = 0;

  // actions (BLE keyboard)
  virtual bool bleReadyToType() = 0;
  virtual bool typeText(const char* text, bool pressEnter) = 0;
  virtual bool typeLogin(const UxEntry& e) = 0;     // user, Tab, password, Enter

  virtual void beep(UxBeep kind) = 0;

  // ── device / connection modes (control panel) ────────────────────────────
  virtual UxMode mode() = 0;                        // current connection mode
  virtual bool setMode(UxMode m) = 0;               // switch; false if it failed
  virtual UxBattery battery() = 0;                  // full battery summary
  virtual bool bleEnabled() = 0;                    // radio toggle state
  virtual bool setBleEnabled(bool on) = 0;
  virtual bool bleBusy() { return false; }
  virtual const char* lastPowerOff() { return ""; }   // e.g. "PMU 82% > 81%" (battery at last power-off vs now)           // radio is still switching in the background
  virtual int  brightness() = 0;                    // 0..255
  virtual void setBrightness(int b) = 0;
  virtual bool aodEnabled() = 0;                    // always-on display preference
  virtual void setAodEnabled(bool on) = 0;
  virtual uint8_t themeId() = 0;
  virtual bool setThemeId(uint8_t id) = 0;
  virtual uint32_t autoLockMs() = 0;
  virtual bool setAutoLockMs(uint32_t ms) = 0;
  virtual bool hapticsEnabled() = 0;
  virtual void setHapticsEnabled(bool on) = 0;

  // ── settings (v5.6: 12/24-hour clock, time zone, screen timeout) ─────────
  virtual bool time12h() = 0;                       // true = 12-hour AM/PM clock
  virtual void setTime12h(bool on) = 0;
  virtual int  tzOffsetMin() = 0;                   // display offset from UTC, minutes
  virtual bool setTzOffsetMin(int min) = 0;         // clamp to +/- 14 h; false if out of range
  virtual uint32_t screenTimeoutMs() = 0;           // idle -> DIM delay
  virtual void setScreenTimeoutMs(uint32_t ms) = 0;

  // ── vault maintenance (About / Factory reset / Change PIN) ───────────────
  virtual int  entryCountAll() = 0;                 // live (non-trash) entry count, for About
  virtual bool changePin(const char* oldPin, const char* newPin) = 0;
  virtual bool factoryReset() = 0;                  // wipe vault + UI secrets, return to lock

  // version shown on the About page
  virtual const char* fwVersion() = 0;
};

// The UI keeps one global backend pointer (set once at start-up).
UxBackend& ux_backend();
void ux_set_backend(UxBackend* b);
