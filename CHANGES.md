# Port to Waveshare ESP32-S3-Touch-AMOLED-2.06

Firmware retargeted from the custom EdgeHax S3 Pro board. Build with
`pio run -e waveshare-amoled-206`. Pin map: `docs/GPIO_MAP.md` / `include/board_config.h`.

**New files:** `co5300_qspi.*` (panel driver), `amoled_gfx.*` (320x240 canvas scaled to the
panel), `board_i2c.*` (shared I2C helpers), `pmu_manager.*` (AXP2101), `imu_manager.*` (QMI8658).
**Rewritten:** `display_manager.*` (FT3168 touch + panel), `button_manager.*` (BOOT/PWR),
`rtc_manager.cpp` (PCF85063), `audio_manager.*` (ES8311), `diagnostics.*`, `board_config.h`.
**Removed:** `eeprom_manager.*`, `ina219_manager.*`, `mpu_manager.*` (no such hardware here).
**Touched:** `main.cpp`, `ui_screens.*` (sleep/wake, type renames), `qr_display.*`, `platformio.ini`.

Behaviour notes
- BOOT (GPIO0) = OK button and unlock-pattern key; wakes from deep sleep.
- PWR (GPIO10): hold 5 s on the lock screen = power off.
- UP/DOWN/LEFT/RIGHT no longer exist; the touchscreen does all navigation.
- Diagnostics mode: hold a finger on the screen while powering on.

---

# SecureVault boot animation (1 file)

Replace src/display_manager.cpp in your SecureVault project with the one in this zip, then rebuild.

Only DisplayManager::showBootSplash() changed (plus #include <math.h>). main.cpp is untouched
because it already calls disp.showBootSplash() on a normal boot.

Animation: a vault-door ring sweeps around with bolt ticks, a padlock appears open and its
shackle drops shut, the ring flashes on the "click", SECUREVAULT fades in, and a 12-segment
bolt bar fills. Colours: SPLASH_ACCENT / SPLASH_ACCENT_DIM at the top of showBootSplash()
(currently emerald green). boot_splash_preview.png shows frames of it.
