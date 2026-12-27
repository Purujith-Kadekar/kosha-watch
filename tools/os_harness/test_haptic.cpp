// Vibration driver against a fake FreeRTOS timer: alert pattern, 60 s limit, the Vibration switch, motor never left on.
//   sh run_haptic.sh
#include "haptic_manager.h"
#include "board_config.h"
#include <Arduino.h>
#include <freertos/timers.h>
#include <stdio.h>
#include <functional>

static uint32_t g_ms = 0, g_due = 0; static bool g_armed = false, g_motor = false, g_failArm = false;
static TimerCallbackFunction_t g_cb; static std::function<void()> g_onWrite;
void pinMode(int, int) {}
void digitalWrite(int pin, int v) { if (pin != HAPTIC_PIN) return; g_motor = v; if (g_onWrite) { auto f = g_onWrite; g_onWrite = nullptr; f(); } }
uint32_t millis() { return g_ms; }
TimerHandle_t xTimerCreate(const char*, unsigned, int, void*, TimerCallbackFunction_t cb) { g_cb = cb; return (void*)1; }
int xTimerChangePeriod(TimerHandle_t, unsigned t, unsigned) { if (g_failArm) return 0; g_armed = true; g_due = g_ms + t; return pdPASS; }
int xTimerStop(TimerHandle_t, unsigned) { g_armed = false; return pdPASS; }
static void fire() { g_armed = false; g_cb((void*)1); }
struct Run { uint32_t on = 0, longest = 0, pulses = 0, lastOn = 0; };
static Run run(uint32_t ms) {
  Run r; uint32_t cur = 0; bool was = false;
  for (uint32_t i = 0; i < ms; i++) {
    g_ms++; if (g_armed && g_ms >= g_due) fire();
    if (g_motor) { r.on++; cur++; r.lastOn = i; if (!was) r.pulses++; if (cur > r.longest) r.longest = cur; } else cur = 0;
    was = g_motor;
  }
  return r;
}
static int ok = 0, bad = 0;
#define EXPECT(c, m) do { if (c) ok++; else { bad++; printf("  FAIL  %s\n", m); } } while (0)

int main() {
  HapticManager& h = haptics; h.begin();
  h.startAlert(); Run r = run(2099);
  EXPECT(r.pulses == 2 && r.longest == 500 && r.on >= 998 && r.on <= 1000, "one cycle is long, long, pause");
  r = run(70000);
  EXPECT(r.lastOn > 55000 && r.lastOn < 61000, "repeats for 60 s, then stops by itself");
  EXPECT(!g_motor && !g_armed && !h.alerting(), "motor off afterwards");
  h.setEnabled(false); h.play(UxHaptic::Click); EXPECT(!g_motor, "switch off: no touch vibration");
  h.startAlert(); EXPECT(g_motor, "switch off: alerts still vibrate"); h.stopAlert(); EXPECT(!g_motor, "stopAlert turns the motor off");
  h.alertOnce(); r = run(3000); EXPECT(r.pulses <= 2 && r.on >= 500 && !g_motor, "a missed reminder buzzes once");
  h.setEnabled(true);
  h.startAlert(); h.play(UxHaptic::Tick); h.play(UxHaptic::Off); EXPECT(h.alerting(), "key ticks cannot cut an alert short");
  h.stop(); EXPECT(!g_motor && !h.alerting(), "stop() (power-off) ends it");
  // the other core stops the pattern while the timer task is between "switch on" and "arm"
  h.startAlert(); run(500); EXPECT(!g_motor, "in the gap"); g_ms = g_due;
  g_onWrite = [&] { h.stop(); }; fire(); run(5000);
  EXPECT(!g_motor, "a stop() racing the timer callback never leaves the motor on");
  g_failArm = true; h.startAlert(); EXPECT(!g_motor && !h.alerting(), "timer queue full: motor stays off"); g_failArm = false;
  printf("haptic: %d passed, %d failed\n", ok, bad);
  return bad ? 1 : 0;
}
