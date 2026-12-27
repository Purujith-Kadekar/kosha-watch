#pragma once
// ═══════════════════════════════════════════════════════════════════════════════
//  test_hooks.h — non-blocking USB-CDC text commands for HIL stress testing
// ═══════════════════════════════════════════════════════════════════════════════
//  Runs at the existing 115200 baud (platformio.ini: monitor_speed). The parser
//  is a byte-at-a-time state machine: no readString(), no delay(), no loop()
//  starvation. It is only pumped while the binary "SV13" vault protocol is
//  idle, so it cannot steal bytes from the secure-channel handshake.
//
//  Commands (all newline-terminated, case-sensitive):
//    TEST_NEXT_SCREEN   push/advance to the next real UI screen
//    TEST_PREV_SCREEN   pop/go back to the previous real UI screen
//    TEST_TOGGLE_BLE    toggle the BLE radio through the real deferred path
//    TEST_STRESS_UI     queue a bounded burst of redraws/nav/filter changes
//    TEST_STATUS        print heap, PSRAM, uptime and UI state (heartbeat)
//    TEST_POWER         print PMU/PM/fps telemetry for battery probing
//    TEST_UNLOCK <pin>  unlock the vault through the real UI code path
//    TEST_PING          alias of TEST_STATUS
//    TEST_HELP          list the commands
//  T<unix_epoch>        legacy RTC set (moved here from main.cpp, non-blocking)
// ═══════════════════════════════════════════════════════════════════════════════
#include <Arduino.h>

class FirmwareTestHooks {
public:
  void begin();

  // Read + dispatch every available byte. Never blocks. Called from loop()
  // only when the secure serial protocol is not using the port.
  void pump();

  // Advance one queued UI stress action. Called once per loop() iteration.
  void tick();

  // main.cpp's old blocking time-set handler is installed here instead.
  void setTimeSetHandler(void (*handler)(uint32_t epoch));

  static const char* const COMMAND_LIST;

private:
  static constexpr size_t MAX_LINE = 64;
  char   _line[MAX_LINE] = {0};
  size_t _lineLen = 0;

  void (*_timeSetHandler)(uint32_t) = nullptr;

  // Bounded stress sequence — one action per loop() tick, so a burst can
  // never wedge the main loop the way a busy-loop redraw would.
  int      _stressLeft  = 0;
  int      _stressStep  = 0;
  uint32_t _stressNextAt = 0;
  int      _screenCycle = 0;

  void processLine(char* line);
  void dispatch(const char* name, const char* arg);
  void printStatus();
  void unlock(const char* pin);
  void navigate(int dir);
  void toggleBle();
  void stressStep(int step);
};

extern FirmwareTestHooks testHooks;
