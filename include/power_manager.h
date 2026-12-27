#pragma once
// ═══════════════════════════════════════════════════════════════════════════════
//  power_manager.h — device side of the screen power policy (os/os_power.h)
//
//    ACTIVE --> DIM --> (AOD | OFF)      "screen timeout" = time until dark
//
//  Lit screen: light sleep is blocked. Dark: esp_pm light sleeps between loop
//  passes (needs CONFIG_PM_ENABLE and the co5300 change in the Agent 2 report),
//  except while USB is connected. Wake: touch, BOOT, PWR, motion, keepAwake().
// ═══════════════════════════════════════════════════════════════════════════════
#include <Arduino.h>

#include "screen_ctl.h"
#include "board_config.h"                     // PANEL_BRIGHTNESS (un-dim fallback)
#include "os/os_power.h"
class PmuManager;

class PowerManager {
public:
  enum class State { ACTIVE, DIM, OFF };      // OFF also covers AOD

  void begin(IScreenCtl* disp, PmuManager* pmu);

  void setScreenTimeout(uint32_t ms) { os_power_set_timeout_ms(ms); }
  uint32_t screenTimeout() const { return os_power_timeout_ms(); }

  // The brightness the screen returns to when it un-dims (user's slider value);
  // without a getter PANEL_BRIGHTNESS is used.
  void setUserBrightnessFn(uint8_t (*fn)()) { _userBright = fn; }

  void noteActivity();                        // reset the idle timer, undim or wake
  void keepAwake() { noteActivity(); }
  void sleepNow();                            // PWR short press
  void forceOff() { _standby = true; os_power_force_off(); }   // standby: dark even with AOD; a wrist raise is ignored
  uint8_t aodStartBrightness() const { return _aodStart; }
  bool motionWoke() const { return _motionWoke; }   // lit only because of a wrist raise
  void clearMotionWake() { _motionWoke = false; }
  bool wakePressPending() const { return os_power_wake_press_pending(millis()); }

  void update();                              // once per loop pass

  // External power (VBUS or a USB host), refreshed once a second.
  bool externalPower() const { return _extPower; }
  bool takePlugIn() { bool p = _pluggedIn; _pluggedIn = false; return p; }   // one-shot: power was just connected
  void setHold(bool on) { os_power_set_hold(on, millis()); }                 // see os_power.h
  void setUsbProtocolActive(bool on) { _usbBusy = on; }      // Dashboard owns Serial: no battery log text into it

  uint16_t cpuMHz() const { return (uint16_t)getCpuFrequencyMhz(); }
  bool screenOff() const { return os_power_dark(); }
  State state() const {
    OsPowerState s = os_power_state();
    return s == OsPowerState::Active ? State::ACTIVE : s == OsPowerState::Dim ? State::DIM : State::OFF;
  }

  // While dark: true (and wakes) on touch / BOOT / PWR.
  bool pollWake();

  uint32_t loopDelayMs() const { return os_power_dark() ? LOOP_DELAY_OFF_MS : LOOP_DELAY_ACTIVE_MS; }

private:
  IScreenCtl* _disp = nullptr;
  PmuManager* _pmu = nullptr;
  uint32_t _lastWakePoll = 0;
  uint32_t _lastUsbCheck = 0;
  uint32_t _lastLog = 0;
  uint32_t _hostSince = 0;
  bool _onUsb = true;                          // assume USB until checked
  bool _extPower = false, _extKnown = false, _pluggedIn = false, _usbBusy = false;
  uint32_t _litMs = 0, _lastTick = 0;          // lit time and wakes in the current battery-log minute
  uint16_t _wakes = 0, _raises = 0;
  bool _hostSeen = false;
  bool _awakeLocked = false;
  bool _motionWoke = false;
  bool _standby = false;
  uint8_t _aodStart = AOD_BRIGHTNESS;
  int8_t _aodPref = -1;                        // last value read from settings
  uint8_t (*_userBright)() = nullptr;

  uint8_t activeBrightness() const { return _userBright ? _userBright() : PANEL_BRIGHTNESS; }
  void onChange(OsPowerState from, OsPowerState to);
  void syncAodPref();
  void applySleepLock();
  void minuteLog();
  void dumpLog();
};
