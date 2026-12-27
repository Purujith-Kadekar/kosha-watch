#pragma once
// ═══════════════════════════════════════════════════════════════════════════════
//  haptic_manager.h — vibration motor on GPIO18 (Waveshare ESP32-S3-Touch-AMOLED-2.06)
//
//  The board drives an ERM vibration motor through a transistor on GPIO18:
//  HIGH = spin. Simple on/off buzzing feels cheap, so the manager shapes the
//  drive with patterns: short crisp taps for ticks, a double-pulse for "opened",
//  a firm long pulse for errors. Patterns run from a FreeRTOS timer so the
//  caller never blocks.
//
//  Pulse vocabulary (felt, not heard):
//    Tick    12 ms   keypad digits, chips, small toggles
//    Click   20 ms   opening a page / choosing an entry
//    Back    15+15   going back (light double-tap)
//    Ok      20+30   unlock success (strong confirmation)
//    Error   120 ms  wrong PIN / failure
//    Lock    40 ms   vault locked
// ═══════════════════════════════════════════════════════════════════════════════
#include <stdint.h>

enum class UxHaptic : uint8_t { Tick = 0, Click, Back, Ok, Error, Lock, Off };

class HapticManager {
public:
  // Configure the GPIO. Safe to call multiple times.
  void begin();

  // Play a pattern (non-blocking). Anything currently playing is replaced.
  void play(UxHaptic kind);

  // Stop immediately (e.g. on power-off). Ends an alert too.
  void stop();

  // Alarm / timer / reminder vibration: long, long, pause, repeated until stopAlert() or 60 s. It runs even when
  // touch vibration is switched off, and ordinary play() calls cannot cut it short.
  void startAlert();
  void stopAlert();
  void alertOnce();                 // one long, long (a missed reminder); also ignores the switch
  bool alerting() const;

  // Master enable/disable (Settings). Disabled = play() does nothing.
  void setEnabled(bool on) { _enabled = on; }
  bool enabled() const { return _enabled; }

private:
  void _on();
  void _off();
  bool _enabled = true;
  bool _begun = false;
};

extern HapticManager haptics;
