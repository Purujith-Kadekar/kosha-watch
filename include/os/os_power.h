#pragma once
// Screen power state machine (Agent 2). Pure logic: no Arduino, host-testable.
//   Active -> Dim -> Aod (if enabled) or Off.  timeout = time until the screen goes dark.
#include <stdint.h>

enum class OsPowerState : uint8_t { Active, Dim, Aod, Off };

// ---- shared contract ----
OsPowerState os_power_state();                 // any task
void os_power_wake(uint8_t reason);            // any task. 0 touch, 1 button, 2 motion, 3 system
void os_power_set_aod_enabled(bool on);        // loop task
void os_power_set_timeout_ms(uint32_t ms);     // loop task; clamped to 5 s .. 5 min

// ---- driver side (PowerManager, loop task only) ----
typedef void (*OsPowerChangeFn)(OsPowerState from, OsPowerState to, void* ctx);
void     os_power_init(uint32_t nowMs, OsPowerChangeFn fn, void* ctx);
void     os_power_update(uint32_t nowMs);      // consume wakes, apply timeouts
bool     os_power_sleep_now(uint32_t nowMs);
void     os_power_force_off();                  // loop task: panel really off even with AOD enabled (standby)
   // false = ignored (release of the press that woke us)
bool     os_power_dark();                      // Aod or Off
// Hold (external power): idle may dim the screen but never takes it to AOD/Off. PWR (sleep_now / force_off) still does.
// Releasing the hold restarts the idle timer. Loop task only.
void     os_power_set_hold(bool on, uint32_t nowMs);
bool     os_power_held();
bool     os_power_wake_press_pending(uint32_t nowMs);  // a PWR press just woke us and is not yet released
bool     os_power_aod_enabled();
uint32_t os_power_timeout_ms();
uint32_t os_power_dim_after_ms();
