// ═══════════════════════════════════════════════════════════════════════════════
//  test_hooks.cpp — non-blocking USB-CDC text commands for HIL stress testing
// ═══════════════════════════════════════════════════════════════════════════════
//  Design notes:
//   * main.cpp is the ONLY other reader of Serial. It used to swallow every
//     line starting with 'T' (including TEST_*) via a blocking readStringUntil.
//     That reader is replaced by pump() below, which is byte-at-a-time.
//   * SerialProtocol (binary SV13 frames) remains the sole reader whenever a
//     dashboard session is active — main.cpp gates pump() off in that state.
//   * All UI calls are dispatched through the SAME public entry points the
//     touch handlers use; nothing here writes vault data or settings.
// ═══════════════════════════════════════════════════════════════════════════════
#include "test_hooks.h"
#include "os/voice_engine_sr.h"

// v6.3: the TEST_* commands (including TEST_UNLOCK <pin>!) exist ONLY in builds made with
// -DUX_TEST_HOOKS=1 (PlatformIO env `ux-test`). A normal build keeps just the non-blocking
// legacy T<epoch> time-set parser, which fixes main.cpp's blocking readStringUntil().
#ifndef UX_TEST_HOOKS
#define UX_TEST_HOOKS 0
#endif
#ifndef UX_NEW_UI
#define UX_NEW_UI 0
#endif
#define TH_ACTIVE (UX_TEST_HOOKS && UX_NEW_UI)

#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include <esp_heap_caps.h>

#include "board_config.h"   // SANE_EPOCH for the legacy T<epoch> command
#include "rtc_manager.h"

#if TH_ACTIVE
  #include "ux_runtime.h"
  #include "ux_backend.h"
  #include "ux_nav.h"
  #include "ux_screens.h"
  #include "ux_port.h"
#endif

const char* const FirmwareTestHooks::COMMAND_LIST =
  "TEST_NEXT_SCREEN,TEST_PREV_SCREEN,TEST_TOGGLE_BLE,TEST_STRESS_UI,"
  "TEST_STATUS,TEST_POWER,TEST_UNLOCK,TEST_PING,TEST_HELP";

FirmwareTestHooks testHooks;

// ═══════════════════════════════════════════════════════════════════════════════
//  Lifecycle / byte receiver
// ═══════════════════════════════════════════════════════════════════════════════
void FirmwareTestHooks::begin() {
  _lineLen = 0;
  _stressLeft = 0;
  _stressStep = 0;
  _screenCycle = 0;
#if TH_ACTIVE
  Serial.printf("[TEST_HOOKS] ready baud=115200 cmds=%s\n", COMMAND_LIST);
#endif
}

void FirmwareTestHooks::setTimeSetHandler(void (*handler)(uint32_t)) {
  _timeSetHandler = handler;
}

void FirmwareTestHooks::pump() {
  // Drain the entire RX FIFO in one call, but spend O(1) per byte.
  while (Serial.available() > 0) {
    const uint8_t b = (uint8_t)Serial.read();

    if (b == '\n' || b == '\r') {
      if (_lineLen > 0) {
        _line[_lineLen] = '\0';
        processLine(_line);
        _lineLen = 0;
      }
      continue;
    }

    // Anything non-printable (stray binary frame bytes, noise) invalidates
    // the current text line. This keeps the parser resynchronised.
    if (b < 0x20 || b >= 0x7F) {
      _lineLen = 0;
      continue;
    }

    if (_lineLen + 1 >= sizeof(_line)) {
      _lineLen = 0;                 // overlong line: drop it, stay in sync
      continue;
    }
    _line[_lineLen++] = (char)b;
    _line[_lineLen] = '\0';
  }
}

#if OS_CFG_VOICE_DIAG
// Bench commands (build env watchos-voicediag). Neither one unlocks anything or stores audio.
static bool voiceDiagCommand(const char* line) {
  if (strcmp(line, "MICTEST") == 0) { os_voice_mic_test(); return true; }
  if (strcmp(line, "WAKETEST") == 0) {
    if (!os_voice_engine()->available()) Serial.println("[waketest] engine unavailable (model, mic or enrollment)");
    else { Serial.println("[waketest] say \"Hi ESP\" after the 'listening' line"); os_voice_engine()->startListening(OS_CFG_VOICE_WINDOW_MS); }
    return true;
  }
  return false;
}
#endif

void FirmwareTestHooks::processLine(char* line) {
  size_t n = strlen(line);
  while (n > 0 && (line[n - 1] == ' ' || line[n - 1] == '\t')) line[--n] = '\0';
#if OS_CFG_VOICE_DIAG
  if (voiceDiagCommand(line)) return;
#endif

  if (strncmp(line, "TEST_", 5) == 0) {
#if TH_ACTIVE
    char* arg = strchr(line, ' ');
    if (arg) {
      *arg++ = '\0';
      while (*arg == ' ') arg++;
    }
    Serial.printf("[TEST_ACK] %s\n", line);
    // Navigation / stress commands count as real user interaction so the
    // watch does not sleep mid-fuzz. Passive probes (STATUS/POWER/PING) do
    // NOT — otherwise a battery probe could never observe the screen timing
    // out. This is why the earlier fuzz runs never hit an idle power-off.
    if (strcmp(line, "TEST_STATUS") != 0 &&
        strcmp(line, "TEST_PING") != 0 &&
        strcmp(line, "TEST_POWER") != 0 &&
        strncmp(line, "TEST_HELP", 9) != 0) {
      uxRuntimeTestKeepAwake();
    }
    dispatch(line + 5, arg ? arg : "");
#endif   // TH_ACTIVE: in a production build a TEST_* line is simply ignored
    return;
  }

  // Legacy serial time-set: T<unix_epoch>. Kept verbatim in behaviour,
  // minus the blocking readStringUntil() in main.cpp.
  if (line[0] == 'T' && n > 1) {
    bool digits = true;
    for (size_t i = 1; i < n; i++) {
      if (!isdigit((unsigned char)line[i])) { digits = false; break; }
    }
    if (digits) {
      uint32_t epoch = strtoul(line + 1, nullptr, 10);
      if (_timeSetHandler) _timeSetHandler(epoch);
      return;
    }
  }
  // Unknown text is intentionally ignored — the host logger already has it.
}

#if TH_ACTIVE
// ═══════════════════════════════════════════════════════════════════════════════
//  Command dispatch
// ═══════════════════════════════════════════════════════════════════════════════
void FirmwareTestHooks::dispatch(const char* name, const char* arg) {
  if (strcmp(name, "STATUS") == 0 || strcmp(name, "PING") == 0) {
    printStatus();
  } else if (strcmp(name, "POWER") == 0) {
#if UX_NEW_UI
    uxRuntimeTestPowerStatus();
#else
    ui.testPowerStatus();
#endif
  } else if (strcmp(name, "NEXT_SCREEN") == 0) {
    navigate(+1);
  } else if (strcmp(name, "PREV_SCREEN") == 0) {
    navigate(-1);
  } else if (strcmp(name, "TOGGLE_BLE") == 0) {
    toggleBle();
  } else if (strcmp(name, "STRESS_UI") == 0) {
    // A bounded burst: 24 small UI actions, one per loop() tick (~8 ms).
    _stressLeft = 24;
    _stressNextAt = millis();
    Serial.println("[TEST_STRESS] queued 24 UI steps");
  } else if (strcmp(name, "UNLOCK") == 0) {
    unlock(arg);
  } else if (strcmp(name, "HELP") == 0) {
    Serial.printf("[TEST_HELP] %s | T<epoch> sets RTC\n", COMMAND_LIST);
  } else {
    Serial.printf("[TEST_HOOKS] unknown command '%s'\n", name);
  }
}

void FirmwareTestHooks::printStatus() {
  const uint32_t up    = millis();
  const uint32_t heap  = ESP.getFreeHeap();
  const uint32_t intr  = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
  const uint32_t psram = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
  const uint32_t blk   = heap_caps_get_largest_free_block(MALLOC_CAP_DEFAULT);

  Serial.printf("[TEST_STATUS] uptime_ms=%lu heap_free=%lu heap_internal=%lu "
                "psram_free=%lu largest_block=%lu ",
                (unsigned long)up, (unsigned long)heap, (unsigned long)intr,
                (unsigned long)psram, (unsigned long)blk);

#if UX_NEW_UI
  ux_port_lock();
  const int  depth = ux_nav_depth();
  const bool bleOn = ux_backend().bleEnabled();
  const int  mode  = (int)ux_backend().mode();
  const int  fps   = ux_port_fps();
  ux_port_unlock();
  Serial.printf("ui=ux nav_depth=%d mode=%d ble=%d fps=%d stress=%d\n",
                depth, mode, bleOn ? 1 : 0, fps, _stressLeft);
#else
  Serial.printf("ui=legacy screen=%s ble_conn=%d mode=%d stress=%d\n",
                ui.testScreenName(), ble.isConnected() ? 1 : 0,
                ui.testHidMode(), _stressLeft);
#endif
}

void FirmwareTestHooks::unlock(const char* pin) {
  if (!pin || pin[0] == '\0') {
    Serial.println("[TEST_UNLOCK] no PIN supplied");
    return;
  }
#if UX_NEW_UI
  // unlock() derives the key (PBKDF2, blocking). Do it OUTSIDE the LVGL lock
  // so the render task is not frozen for the whole derivation.
  UxUnlockResult r = ux_backend().unlock(pin);
  if (r.status == UxUnlock::Ok) {
    ux_port_lock();
    ux_nav_unlock_to(ux_list_page());
    ux_port_unlock();
  }
  Serial.printf("[TEST_UNLOCK] status=%d ok=%d\n", (int)r.status,
                r.status == UxUnlock::Ok ? 1 : 0);
#else
  const bool ok = ui.testUnlock(pin);
  Serial.printf("[TEST_UNLOCK] ok=%d\n", ok ? 1 : 0);
#endif
}

void FirmwareTestHooks::navigate(int dir) {
#if UX_NEW_UI
  ux_port_lock();
  if (dir > 0) {
    // Exercise the real nav stack (push animation + rebuild factory). Keep
    // the stack shallow so a long fuzz run can't grow it without bound.
    if (ux_nav_depth() >= 4) ux_nav_pop();
    switch (_screenCycle++ % 3) {
      case 0: ux_nav_push(ux_list_page(),     ux_list_page);     break;
      case 1: ux_nav_push(ux_settings_page(), ux_settings_page); break;
      default: ux_nav_push(ux_about_page(),   ux_about_page);    break;
    }
  } else {
    ux_nav_pop();
  }
  ux_port_unlock();
#else
  ui.testNavigate(dir);
#endif
}

void FirmwareTestHooks::toggleBle() {
#if UX_NEW_UI
  const bool accepted = ux_backend().setBleEnabled(!ux_backend().bleEnabled());
  Serial.printf("[TEST_BLE] toggle accepted=%d wants=%d\n",
                accepted ? 1 : 0, ux_backend().bleEnabled() ? 1 : 0);
#else
  const bool accepted = ui.testToggleBle();
  Serial.printf("[TEST_BLE] switch accepted=%d\n", accepted ? 1 : 0);
#endif
}

void FirmwareTestHooks::stressStep(int step) {
#if UX_NEW_UI
  ux_port_lock();
  switch (step % 8) {
    case 0: ux_list_set_filter((step / 8) % 7); break;
    case 1: if (ux_nav_depth() < 4) ux_nav_push(ux_settings_page(), ux_settings_page); break;
    case 2: ux_nav_pop(); break;
    case 3: ux_panel_open(); break;
    case 4: ux_panel_close(); break;
    case 5: ux_clocks_changed(); break;
    case 6: if (ux_nav_depth() < 4) ux_nav_push(ux_about_page(), ux_about_page); break;
    default: ux_nav_pop(); break;
  }
  ux_port_unlock();
#else
  ui.testStressStep(step);
#endif
}

// ═══════════════════════════════════════════════════════════════════════════════
//  Per-loop advance of a queued stress burst (never blocks)
// ═══════════════════════════════════════════════════════════════════════════════
void FirmwareTestHooks::tick() {
  if (_stressLeft <= 0 || millis() < _stressNextAt) return;
  stressStep(_stressStep++);
  --_stressLeft;
  _stressNextAt = millis() + 8;
  if (_stressLeft == 0) Serial.println("[TEST_STRESS] burst complete");
}

#else   // production build: no-op stubs, the parser above only handles T<epoch>
void FirmwareTestHooks::dispatch(const char*, const char*) {}
void FirmwareTestHooks::printStatus() {}
void FirmwareTestHooks::unlock(const char*) {}
void FirmwareTestHooks::navigate(int) {}
void FirmwareTestHooks::toggleBle() {}
void FirmwareTestHooks::stressStep(int) {}
void FirmwareTestHooks::tick() {}
#endif
