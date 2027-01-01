// ═══════════════════════════════════════════════════════════════════════════════
//  main.cpp — SecureVault v9.20-v5.3.1 (PlatformIO)
//  Waveshare ESP32-S3-Touch-AMOLED-2.06 hardware password manager
//  (ported from the EdgeHax ESP32-S3 S3-PRO board)
//  Developed by Purujith Kadekar
// ═══════════════════════════════════════════════════════════════════════════════
// Every feature is a standalone manager class in include/ + src/ — this file
// only wires them together and runs the loop. See README.md for the full
// module list and wiring notes.
//
// F8/F10/F11/F14/F15/F16: Architectural fixes integrated into the boot
// sequence. See individual headers for details.
#include <Arduino.h>
#include <LittleFS.h>
#if defined(OS_ENABLED) && OS_ENABLED
#include "os/os_config.h"
#include "os/os_security.h"
#endif
#include <esp_sleep.h>
// gpio_reset_pin() is available via Arduino.h → driver/gpio.h — no need for
// the ESP-IDF-specific driver/rtc_io.h header which may not be on the include
// path in all PlatformIO dual-framework builds.
#include <esp_heap_caps.h>
#include <driver/gpio.h>
#include "board_config.h"
// F16: board_config.h no longer defines C_* macros. Files that use color
// variables must include ui_theme.h (which declares the extern uint16_t C_*).
#include "ui_theme.h"       // F16: color variables (extern uint16_t C_*)
#include "display_manager.h"
#include "rtc_manager.h"
#include "imu_manager.h"
#include "board_i2c.h"
#if UX_NEW_UI
#include "ux_runtime.h"   // new LVGL user interface (build env "ux")
#include "ux_backend.h"   // connection-mode check before pumping text commands
#endif
#include "button_manager.h"
#include "sd_manager.h"
#include "vault_manager.h"
#include "audio_manager.h"
#include "ble_keyboard_manager.h"
#include "ui_screens.h"
#include "diagnostics.h"
#include "duress_manager.h"
#include "pmu_manager.h"
#include "session_context.h"  // F6: single authoritative PIN holder
// F8: Singleton initialization declarations
#include "ap_mode_manager.h"
#include "web_auth_manager.h"
#include "secure_layer_manager.h"
#include "url_obfuscation_manager.h"
#include "method_tunneling_manager.h"
#include "header_obfuscation_manager.h"
#include "traffic_obfuscation_manager.h"
// F10: State machine coordination
#include "state_coordinator.h"
// F11: Unified settings/persistence
#include "settings_manager.h"
// F14: Initialization orchestrator
#include "init_orchestrator.h"
// F15: Error framework
#include "error_framework.h"
// HIL stress-test hooks (non-blocking USB-CDC text commands)
#include "test_hooks.h"

DisplayManager     disp;
RtcManager         rtc;
ImuManager         mpu;
ButtonManager      btn;
SdManager          sd;
VaultManager       vault;
AudioManager       audio;
BleKeyboardManager ble;
SerialProtocol     serialProto;
DuressManager      duress;
PmuManager         pmu;

// F6: SessionContext — single authoritative holder of the vault PIN.
// Eliminates 5+ separate char[] PIN copies across components.
// Created here as a global, passed by reference/pointer to all components.
SessionContext sessionCtx;

UiController ui(disp, vault, rtc, mpu, btn, ble, audio, serialProto, duress, pmu, sessionCtx);

// ═══════════════════════════════════════════════════════════════════════════════
//  F14: Init function wrappers for the orchestrator
//  Each component's begin() is wrapped in a static function so the
//  orchestrator can call it via a function pointer.
// ═══════════════════════════════════════════════════════════════════════════════
static bool initSerial()      { Serial.setRxBufferSize(8192); Serial.begin(115200); Serial.setTxTimeoutMs(2); delay(200); return true; }
#if UX_NEW_UI
static bool initDisplay()     { return uxRuntimeInitDisplay(); }   // panel + touch + LVGL core
#else
static bool initDisplay()     { return disp.begin(); }
#endif
static bool initRTC()         { return rtc.begin(); }
static bool initMPU()         { bool ok = mpu.begin(); if (!ok) logError(ErrSeverity::ERROR, ErrCode::MPU_INIT_FAILED, ErrSubsystem::ERR_MPU, "QMI8658 begin() failed"); return ok; }
static bool initButtons()     { btn.begin(); return true; }
static bool initSD()          { return sd.begin(); }
static bool initAudio()       { return audio.begin(); }
static bool initBLE()         { 
#if defined(OS_ENABLED) && OS_ENABLED
  bool ok = ble.begin(OS_CFG_BLE_NAME);          // WatchOS: the Ventuno board finds the watch by this name
#else
  bool ok = ble.begin("SecureVault");
#endif
   ble.setVault(&vault); return ok; }
static bool initVault()       { vault.begin(); return true; }
static bool initPMU()         { return pmu.begin(); }
static bool initSettingsMgr() { return settingsMgr.begin(); }

// F8: Singleton init wrappers — called in explicit dependency order.
// These call getInstance().begin() on each singleton BEFORE any other
// component uses them. If getInstance() is called before begin(), the
// singleton auto-initializes with a warning (safe fallback).
static bool initAPMode()            { return APModeManager::getInstance().begin(); }
static bool initWebAuth()           { return WebAuthManager::getInstance().begin(); }
static bool initSecureLayer()       { return SecureLayerManager::getInstance().begin(); }
static bool initURLObfuscation()    { return URLObfuscationManager::getInstance().begin(); }
static bool initMethodTunneling()   { return MethodTunnelingManager::getInstance().begin(); }
static bool initHeaderObfuscation() { return HeaderObfuscationManager::getInstance().begin(); }
static bool initTrafficObfuscation() { return TrafficObfuscationManager::getInstance().begin(); }

// Legacy serial time-set (T<epoch>). Moved out of loop() into the non-blocking
// text parser so TEST_* commands are no longer swallowed by readStringUntil().
static void applySerialTime(uint32_t epoch) {
#if defined(OS_ENABLED) && OS_ENABLED
  // PIN lockout deadlines are stored as RTC time: a locked watch must not let USB move the clock.
  if (osSecurity.pinSet() && !osSecurity.unlocked()) { Serial.println("[RTC] Rejected: unlock the watch first"); return; }
#endif
  if (epoch >= SANE_EPOCH) {
    rtc.writeRTCFromEpoch(epoch);
    Serial.printf("[RTC] Set to epoch %lu\n", (unsigned long)epoch);
  } else {
    Serial.println("[RTC] Rejected — timestamp before 2024-01-01");
  }
}

// True if a finger has been resting on the FT3168 touchscreen for ~0.5 s at power-up.
// Only needs the I2C bus, so it runs before the display is brought up.
static bool touchHeldAtBoot() {
  if (!boardI2cBegin()) return false;
  delay(300);                                   // FT3168 needs ~300 ms after power-up
  int hits = 0;
  for (int i = 0; i < 5; i++) {
    uint8_t b = 0;
    if (i2cReadReg(FT3168_I2C_ADDR, 0x02, b) && (b & 0x0F) > 0 && (b & 0x0F) <= 2) hits++;
    delay(40);
  }
  return hits >= 5;
}

void setup() {
  // ═══════════════════════════════════════════════════════════════════════════════
  //  Phase 0: Serial + diagnostics (before anything else)
  // ═══════════════════════════════════════════════════════════════════════════════
  // v10.3 FIX: Increase USB CDC RX buffer from default 256 bytes to 8KB.
  Serial.setRxBufferSize(8192);
  Serial.begin(115200);
  // A PC that opened the port and stopped reading must not stall the UI or Bluetooth (default: up to 2 s per print).
  Serial.setTxTimeoutMs(2);
  delay(200);

  // HIL stress hooks: install the old T<epoch> handler into the new
  // non-blocking parser and announce the command set to the host runner.
  testHooks.setTimeSetHandler(applySerialTime);
  testHooks.begin();

  // Check if waking from deep sleep
  esp_sleep_wakeup_cause_t wakeup_reason = esp_sleep_get_wakeup_cause();
  bool fromDeepSleep = (wakeup_reason != ESP_SLEEP_WAKEUP_UNDEFINED);
  if (fromDeepSleep) {
    Serial.println("[BOOT] Waking from deep sleep.");
  }

  // ── Release the amplifier-pin hold set before deep sleep ──────────
  // enterPowerOff() latches PA_CTRL low across deep sleep so the speaker amp
  // can't float on; free the pin again now that we're running.
  gpio_deep_sleep_hold_dis();
  gpio_hold_dis((gpio_num_t)PA_CTRL);

  if (fromDeepSleep) {
    // ── Resume path: woke from deep sleep (BOOT button pressed) ────────
    // ext0 wake on GPIO0 going LOW. A single press is a deliberate action,
    // so resume immediately — no hold-duration check needed.
    Serial.println("[BOOT] Woke from deep sleep — BOOT button pressed. Resuming.");
  } else {
    // Cold boot — diagnostics mode if a finger is resting on the touchscreen.
    // (The original board used a TTP223 pad held at power-on; PWR can't be
    //  used here because pressing it is how the watch is switched on.)
    if (touchHeldAtBoot()) {
      Serial.println("\n[BOOT] Touchscreen held at power-on — entering diagnostics mode.");
      Diagnostics::runAll();
      Serial.println("[BOOT] Diagnostics complete. Reset the device to boot normally.");
      while (true) delay(1000);
    }
  }

  // ═══════════════════════════════════════════════════════════════════════════════
  //  Phase 1: LittleFS mount (must succeed before settings_manager)
  // ═══════════════════════════════════════════════════════════════════════════════
  bool fsOK = false;
  static const char* LFS_BASE_PATH = "/littlefs";
  static const char* LFS_PARTITION_LABEL = "littlefs";

  fsOK = LittleFS.begin(false, LFS_BASE_PATH, 10, LFS_PARTITION_LABEL);
  if (fsOK) {
    Serial.println("[LittleFS] Mounted on first attempt.");
  } else {
    Serial.println("[LittleFS] Plain mount failed, attempting format...");
    LittleFS.format();
    fsOK = LittleFS.begin(false, LFS_BASE_PATH, 10, LFS_PARTITION_LABEL);
    if (fsOK) {
      Serial.println("[LittleFS] Formatted and mounted successfully.");
    } else {
      Serial.println("[LittleFS] Format+mount failed, trying format-on-fail...");
      fsOK = LittleFS.begin(true, LFS_BASE_PATH, 10, LFS_PARTITION_LABEL);
      if (fsOK) {
        Serial.println("[LittleFS] Mounted via format-on-fail.");
      } else {
        Serial.println("[LittleFS] ERROR: All mount attempts failed!");
        logError(ErrSeverity::CRITICAL, ErrCode::LITTLEFS_MOUNT_FAILED, ErrSubsystem::ERR_LITTLEFS,
                 "All 3 LittleFS mount attempts failed");
      }
    }
  }

  // ═══════════════════════════════════════════════════════════════════════════════
  //  Phase 2: F14 — Initialization Orchestrator (dependency-aware boot)
  // ═══════════════════════════════════════════════════════════════════════════════
  InitOrchestrator initOrch;

  // No-dependency components (can init anytime after Serial/LittleFS)
  initOrch.addComponent("Serial",         nullptr,          true, nullptr);
  initOrch.addComponent("LittleFS",       nullptr,          false, nullptr);  // soft — already mounted above
  initOrch.addComponent("Display",        initDisplay,      true, nullptr);
  initOrch.addComponent("RTC",            initRTC,          true, nullptr);
  initOrch.addComponent("Buttons",        initButtons,      true, nullptr);

  // I2C bus components (depend on RTC bringing up I2C)
  initOrch.addComponent("MPU",            initMPU,          false, "RTC");    // soft — QMI8658, screen rotation is optional
  initOrch.addComponent("PMU",            initPMU,          false, "RTC");    // soft — AXP2101, battery % is optional

  // Other peripherals
  initOrch.addComponent("SD",             initSD,           false, nullptr);  // soft — demo vault works without SD
  initOrch.addComponent("Audio",          initAudio,        false, nullptr);  // soft — audio cues are optional

  // BLE (no hard deps, but needs display for pairing screen)
  initOrch.addComponent("BLE",            initBLE,          false, "Display"); // soft — BLE typing is optional

  // Vault (depends on SD for loading vault.db, but demo vault works without)
  initOrch.addComponent("Vault",          initVault,        false, "SD");  // soft: a "required" entry is SKIPPED without SD, leaving the vault unallocated

  // F8: Singleton initializations
  initOrch.addComponent("APModeManager",       initAPMode,            false, nullptr);
  initOrch.addComponent("WebAuthManager",      initWebAuth,           false, "APModeManager");
  initOrch.addComponent("SecureLayerManager",  initSecureLayer,       false, "WebAuthManager");
  initOrch.addComponent("URLObfuscationManager",    initURLObfuscation,    false, "SecureLayerManager");
  initOrch.addComponent("MethodTunnelingManager",   initMethodTunneling,   false, "URLObfuscationManager");
  initOrch.addComponent("HeaderObfuscationManager", initHeaderObfuscation, false, "MethodTunnelingManager");
  initOrch.addComponent("TrafficObfuscationManager", initTrafficObfuscation, false, "HeaderObfuscationManager");

  // Settings manager (depends on LittleFS and SD/NVS being ready)
  initOrch.addComponent("SettingsManager", initSettingsMgr, false, "LittleFS,SD");

  // Run the orchestrated init sequence.
  initOrch.run();

  // ═══════════════════════════════════════════════════════════════════════════════
  //  Phase 3: Post-init — deep sleep resume / boot splash
  // ═══════════════════════════════════════════════════════════════════════════════
#if UX_NEW_UI
  if (fromDeepSleep) audio.begin();               // (the new UI has no separate resume screen)
#else
  if (fromDeepSleep) {
    Serial.println("[BOOT] Showing resume screen...");
    // The panel was fully re-initialised (and switched on) by disp.begin();
    // just start from a black canvas.
    disp.tft().fillScreen(0x0000);
    // Audio needs its own init before we can play the UNLOCK tone.
    audio.begin();
  } else {
    disp.showBootSplash();
  }
#endif

  // ═══════════════════════════════════════════════════════════════════════════════
  //  Phase 4: Theme + UI
  // ═══════════════════════════════════════════════════════════════════════════════
  // v10.4: Load the saved theme from NVS BEFORE showResumeScreen() so the
  // resume animation uses the correct background color.
#if UX_NEW_UI
  uxRuntimeBegin(vault, rtc, pmu, ble, audio, sessionCtx, duress, mpu, btn, serialProto);
#else
  ui.loadTheme();

  if (fromDeepSleep) {
    ui.showResumeScreen();
  }

  ui.begin();
#endif

  // ═══════════════════════════════════════════════════════════════════════════════
  //  Phase 5: Boot summary
  // ═══════════════════════════════════════════════════════════════════════════════
  bool rtcOK   = initOrch.isAvailable("RTC");
  bool sdOK    = initOrch.isAvailable("SD");
  bool audioOK = initOrch.isAvailable("Audio");
  bool bleOK   = initOrch.isAvailable("BLE");
  bool pmuOK   = initOrch.isAvailable("PMU");
  bool imuOK   = initOrch.isAvailable("MPU");

  // F15: Log any init failures to the error framework for diagnostics.
  if (!rtcOK)   logError(ErrSeverity::WARN, ErrCode::RTC_INIT_FAILED, ErrSubsystem::ERR_RTC, "RTC not available — time may be wrong");
  if (!sdOK)    logError(ErrSeverity::WARN, ErrCode::SD_INIT_FAILED, ErrSubsystem::ERR_SD, "SD not available — using demo vault");
  if (!bleOK)   logError(ErrSeverity::WARN, ErrCode::BLE_INIT_FAILED, ErrSubsystem::ERR_BLE, "BLE not available — no typing mode");
  if (!fsOK)    logError(ErrSeverity::WARN, ErrCode::LITTLEFS_MOUNT_FAILED, ErrSubsystem::ERR_LITTLEFS, "LittleFS not available — settings may not persist");
  if (!audioOK) logError(ErrSeverity::INFO, ErrCode::AUDIO_INIT_FAILED, ErrSubsystem::ERR_AUDIO, "Audio not available — no sound feedback");

  Serial.println("═══════════════════════════════════════════");
  Serial.println("  SecureVault v9.20-v5.3.1 — ready");
  Serial.printf("  RTC:   %s\n", rtcOK   ? "OK" : "NOT FOUND");
  Serial.printf("  SD:    %s\n", sdOK    ? "OK" : "NOT PRESENT (using demo vault)");
  Serial.printf("  Audio: %s\n", audioOK ? "OK" : "NOT FOUND");
  Serial.printf("  BLE:   %s\n", bleOK   ? "OK" : "FAILED TO START");
  Serial.printf("  PMU:   %s\n", pmuOK ? "OK (AXP2101)" : "NOT FOUND (battery % hidden)");
  Serial.printf("  IMU:   %s\n", imuOK ? "OK (QMI8658)" : "NOT FOUND (no auto-rotate)");
#if !UX_NEW_UI
  Serial.printf("  Touch: %s\n", disp.touchOK() ? "OK (FT3168)" : "NOT FOUND");
#endif
  Serial.printf("  LittleFS: %s\n", fsOK ? "OK" : "MOUNT FAILED");
  Serial.println("═══════════════════════════════════════════");

  // F15: Print the error ring buffer if any errors were logged during boot.
  printErrorRing();
}

void loop() {
  // ── Non-blocking serial text commands ──────────────────────────────────
  // The binary SV13 vault protocol owns Serial while Dashboard Mode is
  // active (or a secure session is established). Everywhere else the
  // byte-at-a-time parser handles TEST_* commands and legacy T<epoch>.
  // This replaced a blocking readStringUntil() that used to swallow any
  // line starting with 'T' — including every TEST_* command.
#if UX_NEW_UI
  const bool dashActive = (ux_backend().mode() == UxMode::DASHBOARD);
#else
  const bool dashActive = ui.isInDashboardMode();
#endif
  if (!dashActive && !serialProto.sessionEstablished()) {
    testHooks.pump();
  }

#if UX_NEW_UI
  uxRuntimeTick();
#else
  ui.tick();
#endif
  ble.update(); // services any pending BLE domain-sync (autofill) request
  audio.service(); // powers the audio codec down after a period of silence
  testHooks.tick(); // advances a queued TEST_STRESS_UI burst, one step per loop

  // Throttled heap breakdown — internal vs PSRAM vs largest contiguous
  // block. Diagnostic only, does not touch any other subsystem.
  static uint32_t lastHeapLog = 0;
  if (millis() - lastHeapLog > 30000) {
    lastHeapLog = millis();
    Serial.printf(
      "[HeapMon] total_free=%lu internal_free=%lu psram_free=%lu largest_block=%lu\n",
      (unsigned long)ESP.getFreeHeap(),
      (unsigned long)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
      (unsigned long)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
      (unsigned long)heap_caps_get_largest_free_block(MALLOC_CAP_DEFAULT));
  }

#if UX_NEW_UI
  delay(uxRuntimeLoopDelayMs());                   // 8 ms while the screen is on, 50 ms while it is off
#else
  delay(ui.loopDelayMs());                         // 8 ms while the screen is on, 50 ms while it is off
#endif
}
