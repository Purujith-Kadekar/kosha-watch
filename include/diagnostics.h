#pragma once
/*
 * SecureVault -- Hardware Diagnostics Module
 * ---------------------------------------------------------------------
 * Standalone hardware self-test. Deliberately does NOT call into
 * rtc_manager / imu_manager / sd_manager / audio_manager / display_manager
 * internals -- it owns its own bus handles for everything it tests, so it
 * can run independently of boot order and can never corrupt state those
 * managers are relying on.
 *
 * Only dependency: board_config.h, for pin numbers.
 *
 * Hardware: Waveshare ESP32-S3-Touch-AMOLED-2.06 (pins from board_config.h).
 *
 * IMPORTANT CAVEATS:
 *
 * 1. The audio test creates its own AudioManager (I2S0 + ES8311). It must run
 *    BEFORE the normal audio manager initialises (main.cpp enters diagnostics
 *    straight after boot, before any manager is brought up), or in isolation.
 *
 * 2. The touch dump talks to the FT3168 directly over I2C and pulses TP_RESET.
 *    It does not use display_manager.
 *
 * 3. The SD tests do a real write + read-back + delete of `/diag_test.tmp` on
 *    their own SPIClass (HSPI), using the TF slot pins GPIO1/2/3/17. Run in
 *    isolation, not while sd_manager has the card mounted.
 *
 * 4. Entering diagnostics: hold a finger on the touchscreen while powering on.
 */

#include <Arduino.h>

namespace Diagnostics {

// Runs every diagnostic in sequence, printing results to Serial.
// Call this from a dedicated test entry point (not the normal boot
// path) -- see caveats above about I2S/SD bus contention.
void runAll();

// Individual tests, callable standalone if you only want one:
void runI2CScan();          // Scans I2C bus, reports found addresses (expects 0x18 0x34 0x38 0x40 0x51 0x6B)
void runSDTest();           // Write/read-back/delete round-trip test on the microSD card
void runSDSeekWriteTest();  // v10.0: verifies seek()+write() can patch bytes MID-FILE without
                            // truncating what follows -- the SVR1 vault format's incremental
                            // ADD/UPDATE/DELETE depend entirely on this working. Run this once
                            // on real hardware before trusting the new vault_manager.cpp.
void runI2SToneSweep();     // Plays the UI tones through ES8311 + speaker
void runButtonLadderDump(); // Prints BOOT (GPIO0) / PWR (GPIO10) state changes for 15 s (name kept for compatibility)
void runTouchRawDump();     // Prints raw FT3168 touch coordinates for 15 s

} // namespace Diagnostics
