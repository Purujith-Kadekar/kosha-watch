#include "button_manager.h"
#include "board_config.h"

void ButtonManager::begin() {
  pinMode(BOOT_PIN, INPUT_PULLUP);   // BOOT: LOW when pressed
  pinMode(PWR_PIN, INPUT);           // PWR: driven by the AXP2101 PWR-key circuit, HIGH when pressed
  _okStable = (digitalRead(BOOT_PIN) == LOW);
  _pwrStable = (digitalRead(PWR_PIN) == HIGH);
  _okCand = _okStable;   _okCandCount = 2;
  _pwrCand = _pwrStable; _pwrCandCount = 2;
  // If a button is already down at start-up it stays "disarmed" until released.
  _okArmed = !_okStable;
  _touchArmed = !_pwrStable;
}

// Returns the debounced level: a new level must be seen on 2 consecutive polls.
static inline bool debounce(bool raw, bool& cand, int& cnt, bool& stable) {
  if (raw == cand) { if (cnt < 2) cnt++; }
  else { cand = raw; cnt = 1; }
  if (cnt >= 2) stable = cand;
  return stable;
}

void ButtonManager::poll() {
  unsigned long now = millis();

  bool okRaw  = (digitalRead(BOOT_PIN) == LOW);
  bool pwrRaw = (digitalRead(PWR_PIN) == HIGH);
  bool okNow  = debounce(okRaw,  _okCand,  _okCandCount,  _okStable);
  bool pwrNow = debounce(pwrRaw, _pwrCand, _pwrCandCount, _pwrStable);

  // ── PWR key ────────────────────────────────────────────────────────
  _touchPressed = false;
  _touchReleased = false;
  if (!_touchArmed) {
    if (!pwrNow) _touchArmed = true;     // released once -> armed
    pwrNow = false;
  }
  if (pwrNow && !_prevTouchRaw) {
    _touchState = true;
    _touchStartTime = now;
    _touchPressed = true;
  } else if (!pwrNow && _prevTouchRaw) {
    _lastTouchDuration = now - _touchStartTime;
    _touchState = false;
    _touchReleased = true;
  }
  _prevTouchRaw = pwrNow;

  // ── BOOT button (= OK) ─────────────────────────────────────────────
  _okPressed = false;
  _okReleased = false;
  if (!_okArmed) {
    if (!okNow) _okArmed = true;
    okNow = false;
  }
  if (okNow && !_prevOkRaw) {
    _okState = true;
    _okStartTime = now;
    _okPressed = true;
  } else if (!okNow && _prevOkRaw) {
    _lastOkDuration = now - _okStartTime;
    _okState = false;
    _okReleased = true;
  }
  _prevOkRaw = okNow;

  // ── Event state: only BOOT produces a navigation event (OK) ────────
  BtnEvent newState = okNow ? BtnEvent::OK : BtnEvent::IDLE;
  _pressed = (_prev == BtnEvent::IDLE) && (newState != BtnEvent::IDLE);
  _prev = newState;
  _state = newState;
}
