#include "haptic_manager.h"
#include "board_config.h"
#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <freertos/timers.h>

// Pattern = alternating on/off durations (ms), terminated by 0. The timer
// chains the segments by re-arming itself.
struct Seg { uint16_t on; uint16_t off; };
static const Seg PATTERNS[][6] = {
  /* Tick  */ {{12, 0}, {0, 0}, {0, 0}, {0, 0}, {0, 0}, {0, 0}},
  /* Click */ {{20, 0}, {0, 0}, {0, 0}, {0, 0}, {0, 0}, {0, 0}},
  /* Back  */ {{15, 30}, {15, 0}, {0, 0}, {0, 0}, {0, 0}, {0, 0}},
  /* Ok    */ {{20, 50}, {35, 0}, {0, 0}, {0, 0}, {0, 0}, {0, 0}},
  /* Error */ {{120, 0}, {0, 0}, {0, 0}, {0, 0}, {0, 0}, {0, 0}},
  /* Lock  */ {{40, 0}, {0, 0}, {0, 0}, {0, 0}, {0, 0}, {0, 0}},
};

HapticManager haptics;

static const Seg ALERT[] = {{500, 200}, {500, 900}, {0, 0}};          // long, long, pause
static const Seg ALERT_ONCE[] = {{500, 200}, {500, 0}, {0, 0}};
static const uint32_t ALERT_MAX_MS = 60000;

static TimerHandle_t s_timer = nullptr;
static const Seg* volatile s_pat = nullptr;       // written by app tasks, read by the timer task
static volatile int s_seg = 0;
static volatile bool s_onNow = false;
static volatile bool s_loop = false;              // a repeating alert owns the motor
static uint32_t s_loopStart = 0;

static void _write(bool on) {
  digitalWrite(HAPTIC_PIN, on ? HIGH : LOW);
  s_onNow = on;
}

// A full timer queue must never leave the motor running (it would drain the cell).
static void _arm(uint16_t ms) {
  if (xTimerChangePeriod(s_timer, pdMS_TO_TICKS(ms), 0) != pdPASS) { s_pat = nullptr; s_loop = false; _write(false); }
}

static void timer_cb(TimerHandle_t) {
  // Called when the current segment's ON time or the inter-segment gap ends.
  const Seg* p = s_pat;                             // one copy: stop() on the other core may clear s_pat at any point
  if (!p) { _write(false); return; }                // a stop() raced an earlier expiry: make sure the motor is off
  if (s_onNow) {                                    // ON phase just ended
    _write(false);
    if (p[s_seg].off > 0) { _arm(p[s_seg].off); return; }
  }
  int n = s_seg + 1;
  if (p[n].on == 0) {                               // pattern complete
    if (!s_loop || (uint32_t)(millis() - s_loopStart) >= ALERT_MAX_MS) { s_pat = nullptr; s_loop = false; return; }
    n = 0;
  }
  s_seg = n;
  _write(true);
  _arm(p[n].on);
}

static void _start(const Seg* pat, bool loop) {
  if (!s_timer) return;
  xTimerStop(s_timer, 0);
  s_loop = loop; s_loopStart = millis();
  s_seg = 0; s_pat = pat;
  _write(true);
  _arm(pat[0].on);                                  // ChangePeriod also (re)starts the timer
}

void HapticManager::begin() {
  if (_begun) return;
  _begun = true;
  pinMode(HAPTIC_PIN, OUTPUT);
  _write(false);
  if (!s_timer) s_timer = xTimerCreate("haptic", pdMS_TO_TICKS(1), pdFALSE, nullptr, timer_cb);
}

void HapticManager::play(UxHaptic kind) {
  if (!_begun || !_enabled) return;
  if (kind == UxHaptic::Off) { if (!s_loop) stop(); return; }
  if (s_loop || (int)kind > (int)UxHaptic::Lock) return;      // a ringing alert is not replaced by key ticks
  _start(PATTERNS[(int)kind], false);
}

void HapticManager::startAlert() { if (_begun) _start(ALERT, true); }
void HapticManager::alertOnce() { if (_begun && !s_loop) _start(ALERT_ONCE, false); }
void HapticManager::stopAlert() { if (s_loop) stop(); }
bool HapticManager::alerting() const { return s_loop; }

void HapticManager::stop() {
  if (!_begun) return;
  s_loop = false;
  s_pat = nullptr;
  if (s_timer) xTimerStop(s_timer, 0);
  _write(false);
}
