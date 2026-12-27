#pragma once
// ═══════════════════════════════════════════════════════════════════════════════
//  button_manager.h — BOOT (GPIO0) and PWR (GPIO10) side buttons
//
//  Waveshare ESP32-S3-Touch-AMOLED-2.06 has two side buttons:
//    BOOT  GPIO0   active LOW   -> "OK": confirm, and unlock-pattern entry
//    PWR   GPIO10  active HIGH  -> hold 5 s on the lock screen = power off
//
//  All other navigation is done on the capacitive touchscreen (handled by
//  DisplayManager::getTouchPoint), so UP / DOWN / LEFT / RIGHT never occur on
//  this hardware; the BtnEvent enum keeps those values so the UI's existing
//  switch statements compile unchanged.
//
//  The accessor names below are kept from the original firmware so ui_screens
//  needs no logic changes:
//    ok*      -> BOOT button  (was: joystick centre / "OK")
//    touch*   -> PWR button   (was: TTP223 pad; "touchActive" = PWR is held)
//
//  A press that is still held when the firmware starts (BOOT used to wake from
//  deep sleep, PWR used to switch the watch on) is ignored until it has been
//  released once, so it can't be mistaken for a pattern entry or a power-off.
// ═══════════════════════════════════════════════════════════════════════════════
#include <Arduino.h>

enum class BtnEvent { IDLE, OK, TOUCH, RIGHT, UP, DOWN, LEFT };

class ButtonManager {
public:
  void begin();
  void poll(); // samples both buttons — call periodically (BTN_POLL_MS)

  BtnEvent state() const { return _state; }
  bool pressed() const { return _pressed; } // true only on the rising edge of a new press

  // ── PWR key (GPIO10) hold tracking ─────────────────────────────────
  bool touchActive() const { return _touchState; }
  unsigned long touchHoldDuration() const {
    if (!_touchState) return 0;
    return millis() - _touchStartTime;
  }
  unsigned long lastTouchDuration() const { return _lastTouchDuration; }
  bool touchReleased() const { return _touchReleased; }
  bool touchPressed() const { return _touchPressed; }

  // ── BOOT button (GPIO0) hold tracking ──────────────────────────────
  bool okActive() const { return _okState; }
  unsigned long okHoldDuration() const {
    if (!_okState) return 0;
    return millis() - _okStartTime;
  }
  unsigned long lastOkDuration() const { return _lastOkDuration; }
  bool okReleased() const { return _okReleased; }
  bool okPressed() const { return _okPressed; }

private:
  BtnEvent _state = BtnEvent::IDLE;
  BtnEvent _prev = BtnEvent::IDLE;
  bool _pressed = false;

  // PWR key
  bool _touchState = false;
  bool _prevTouchRaw = false;
  bool _touchArmed = false;          // false until PWR has been seen released once
  unsigned long _touchStartTime = 0;
  unsigned long _lastTouchDuration = 0;
  bool _touchPressed = false;
  bool _touchReleased = false;

  // BOOT button
  bool _okState = false;
  bool _prevOkRaw = false;
  bool _okArmed = false;             // false until BOOT has been seen released once
  unsigned long _okStartTime = 0;
  unsigned long _lastOkDuration = 0;
  bool _okPressed = false;
  bool _okReleased = false;

  // 2-sample debounce
  bool _okCand = false;      int _okCandCount = 0;
  bool _pwrCand = false;     int _pwrCandCount = 0;
  bool _okStable = false;
  bool _pwrStable = false;
};
