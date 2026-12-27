#pragma once
// ═══════════════════════════════════════════════════════════════════════════════
//  ux_runtime.h — glue between the LVGL UI and the rest of the firmware
//  (used when the firmware is built with -DUX_NEW_UI=1)
// ═══════════════════════════════════════════════════════════════════════════════
#include <stdint.h>

class VaultManager;
class RtcManager;
class PmuManager;
class BleKeyboardManager;
class AudioManager;
class SessionContext;
class DuressManager;
class ImuManager;
class ButtonManager;
class SerialProtocol;

// 1) as the "Display" init: panel + touch + LVGL core + render task. No UI objects yet.
bool uxRuntimeInitDisplay();

// 2) after the vault, RTC, PMU, BLE ... are initialised: creates the backend, applies the
//    saved theme and shows the lock screen.
void uxRuntimeBegin(VaultManager& vault, RtcManager& rtc, PmuManager& pmu, BleKeyboardManager& ble,
                    AudioManager& audio, SessionContext& session, DuressManager& duress,
                    ImuManager& imu, ButtonManager& btn, SerialProtocol& serialProto);

// 3) every loop() iteration: power policy, auto-lock, buttons, orientation, pairing overlay,
//    queued Bluetooth typing, AOD switching, connection-mode ticking.
void uxRuntimeTick();
uint32_t uxRuntimeLoopDelayMs();

// 4) call whenever the user genuinely interacts (touch press, button) — the
//    auto-lock clock counts these, NOT animations.
void uxRuntimeNoteActivity();

// 5) the serial protocol singleton (dashboard mode pairing-code display).
class SerialProtocol;
SerialProtocol* uxRuntimeSerial();

// Test hooks (only built with -DUX_TEST_HOOKS=1, env `ux-test`)
void uxRuntimeTestKeepAwake();        // count a serial TEST_* command as user activity
void uxRuntimeTestPowerStatus();      // one [TEST_POWER] telemetry line
