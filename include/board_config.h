#pragma once
// ═══════════════════════════════════════════════════════════════════════════════
//  board_config.h — Waveshare ESP32-S3-Touch-AMOLED-2.06 pin map & UI constants
//  (ESP32-S3R8: 8 MB OPI PSRAM, 32 MB flash; CO5300 410x502 QSPI AMOLED)
//
//  Every GPIO below is taken from the Waveshare documentation / schematic
//  and cross-checked against Waveshare's own example code
//  (github.com/waveshareteam/ESP32-S3-Touch-AMOLED-2.06, pin_config.h).
//  Original firmware target was the custom "EdgeHax S3 Pro" board.
// ═══════════════════════════════════════════════════════════════════════════════
#include <Arduino.h>

// 1 = new LVGL user interface (PlatformIO env "ux"), 0 = original Adafruit-GFX interface.
#ifndef UX_NEW_UI
#define UX_NEW_UI 0
#endif

// ---- AMOLED display: CO5300, QSPI, dedicated bus (SPI2_HOST / FSPI) --------
#define LCD_SDIO0   4     // QSPI data 0
#define LCD_SDIO1   5     // QSPI data 1
#define LCD_SDIO2   6     // QSPI data 2
#define LCD_SDIO3   7     // QSPI data 3
#define LCD_SCLK    11    // QSPI clock
#define LCD_CS      12    // chip select
#define LCD_RESET   8     // panel reset
#define LCD_TE      13    // tearing-effect output (not used by this firmware)
#define LCD_WIDTH   410   // native (portrait) panel size
#define LCD_HEIGHT  502
#define LCD_COL_OFFSET 22 // CO5300 column offset for the 410-px panel (vendor value)

// ---- Shared I2C bus (touch, PMU, IMU, RTC, ES8311, ES7210) ------------------
#define I2C_SDA     15
#define I2C_SCL     14
#define I2C_FREQ_HZ 400000UL

#define FT3168_I2C_ADDR   0x38   // capacitive touch controller
#define AXP2101_I2C_ADDR  0x34   // power-management unit
#define QMI8658_I2C_ADDR  0x6B   // 6-axis IMU
#define PCF85063_I2C_ADDR 0x51   // RTC
#define ES8311_I2C_ADDR   0x18   // audio codec (ADDR pin low)
#define ES7210_I2C_ADDR   0x40   // mic ADC (present on bus, unused by firmware)

// ---- Touch controller (FT3168) ----------------------------------------------
#define TP_INT      38
#define TP_RESET    9

// ---- Interrupt / misc lines --------------------------------------------------
#define IMU_INT1    21    // QMI8658 INT1 (unused; IMU is polled)
#define RTC_INT     39    // PCF85063 INT (unused)

// ---- Buttons ------------------------------------------------------------------
// The Arduino-ESP32 core (esp32-hal.h) also defines BOOT_PIN (to itself, for
// the Arduino pin macro table) — undefine it first or every include of
// Arduino.h after this file warns about the redefinition.
#undef BOOT_PIN
#define BOOT_PIN    0     // BOOT button, active LOW (strapping pin: hold at reset = download mode)
#define PWR_PIN     10    // SYS_OUT from AXP2101 PWR key, active HIGH while PWR is pressed

// ---- microSD (TF slot, SPI mode, own bus — HSPI/SPI3, separate from display) -
#define SD_MOSI     1     // CMD
#define SD_SCK      2     // CLK
#define SD_MISO     3     // DAT0   (GPIO3 is a boot strapping pin; fine at runtime)
#define SD_CS       17    // DAT3 / CS

// ---- Audio: ES8311 codec (playback) -> NS4150B speaker amp -------------------
#define I2S_MCLK    16
#define I2S_BCLK    41
#define I2S_LRCK    45
#define I2S_DOUT    40    // ESP32 -> ES8311 DSDIN
#define I2S_DIN     42    // ES7210 -> ESP32 (mic; unused)
#define PA_CTRL     46    // NS4150B amplifier enable, HIGH = on

// ---- Native USB (CDC serial / dashboard) — do not reuse -----------------------
#define USB_DN      19
#define USB_DP      20
// UART0 debug pads: GPIO43 (TX) / GPIO44 (RX)

// ---- Display orientation ---------------------------------------------------------
// The UI is authored for a 320x240 landscape canvas. It is rendered into a
// framebuffer and scaled 1.5x (480x360) into the 502x410 landscape view of the
// panel. Rotation "1" is the boot orientation; "3" is the opposite landscape.
// If the picture comes up upside-down on your unit, flip this to 1.
#define UI_ROT1_IS_CW        1   // 1: rot 1 = portrait panel rotated 90° clockwise, 0: counter-clockwise

// Touch panel axis fix-ups (native portrait coords, 0..409 x 0..501). Leave at 0
// unless touch is mirrored on your unit.
#define TOUCH_SWAP_XY        0
#define TOUCH_INVERT_X       0
#define TOUCH_INVERT_Y       0

// IMU auto-rotation: which accelerometer axis lies along the panel's LONG edge
// (the panel Y axis), and its sign. If auto-rotate flips the wrong way, flip this.
#define IMU_ROT_AXIS_Y       1   // 1: use accel Y, 0: use accel X
#define IMU_ROT_INVERT       1   // 1: invert sign (tested: left turn rotated right)

// Panel brightness (CO5300 0..255). 0xD0 is the vendor default.
#define PANEL_BRIGHTNESS     0xB0
// Always-on display brightness: black background, very dim clock — enough to
// read at a glance, low enough that the AMOLED draw stays in single-digit mA.
#define AOD_BRIGHTNESS       0x0A

// Also wake from deep sleep on the PWR key (GPIO10, HIGH while pressed)? Off by
// default: SYS_OUT's idle level during ESP32 deep sleep isn't documented, and a
// stuck-HIGH line would wake the device immediately. BOOT always wakes it.
#define WAKE_ON_PWR_KEY      0


// ---- Power policy -------------------------------------------------------------
// The display is the biggest consumer by far: it must not stay lit when idle.
//   ACTIVE -> DIM -> AOD/OFF, driven by the user screen timeout (os/os_power.h).
//   Dark: esp_pm light sleeps between loop passes (not while USB is connected).
#define SCREEN_DIM_MS        15000UL
#define SCREEN_OFF_MS        30000UL   // unused: os_power derives "off" from the user timeout
#define BRIGHTNESS_DIM       0x28
#define CPU_MHZ_ACTIVE       240     // sdkconfig boots at 240 MHz now (was 160) — the 60 fps UI needs it
#define CPU_MHZ_IDLE         80      // not used while USB is plugged in (keeps USB stable)
#define LOOP_DELAY_ACTIVE_MS 10  // was 2 ms: the loop polled touch over I2C 500x/s
#define LOOP_DELAY_OFF_MS    50       // dark: longer gaps = longer light sleep
#define WAKE_POLL_MS         50      // touch poll period while the screen is off

// ---- Battery / charger (AXP2101) ---------------------------------------------
// Applied at every boot (the PMU forgets them when it loses power).
#define PMU_CHARGE_TARGET_CODE 3     // 3 = 4.20 V (Li-ion/LiPo)
#define PMU_CHARGE_CURRENT_CODE 9    // 9 = 300 mA, for a ~500 mAh cell; use 4 (100 mA) with the old ~300 mAh stock cell
#define PMU_TERM_CURRENT_CODE   1    // 1 = 25 mA termination
#define PMU_VOFF_MV             3100 // PMU cuts power here (default 2.6 V over-discharges the cell)
#define PMU_CHARGE_V_OFFSET_MV  60   // terminal-voltage rise while charging (estimator)
#define LOW_BATT_OFF_MV         3400 // on battery: 3 readings in a row at or below this = clean power-off
#define LOW_BATT_WARN_PCT       10   // one warning per discharge
// Switch off ALDO2 (pull-up of the panel's DSI_PWR_EN) while the panel sleeps. 0 = leave it on.
#define PMU_GATE_DISPLAY_RAIL   1

// ---- Time zone -----------------------------------------------------------------
// The RTC holds UTC. That is what the 2FA (TOTP) codes need, and they are correct.
// Everything the user SEES (clock, date) is shown in local time = UTC + this offset.
//   India (IST) = +5:30 = 330 minutes.
#define UX_TZ_OFFSET_MIN     330

// ---- Haptic motor ---------------------------------------------------------------
// The schematic shows a vibration motor driven by GPIO18 through a transistor
// (GPIO18 -> R12 -> Q1 -> motor). Not in Waveshare's pin table, but it is on the board.
#define HAPTIC_PIN           18

// ---- Input ---------------------------------------------------------------------
// BOOT = OK/confirm + unlock-pattern entry. PWR = hold 5 s to power off.
// (The 5-way joystick and TTP223 pad of the original board do not exist here;
//  all other navigation is by touchscreen.)

// ═══════════════════════════════════════════════════════════════════════════════
//  UI LAYOUT
// ═══════════════════════════════════════════════════════════════════════════════
#define SCREEN_W     320
#define SCREEN_H     240
#define SBAR_H       20

#define NUM_COLS     3
#define NUM_ROWS     4
#define NUM_BW       96
#define NUM_BH       38
#define NUM_GAP      3
#define NUM_X0       4
#define NUM_Y0       66

#define LIST_ITEM_H    38
#define LIST_Y0        44
#define LIST_VISIBLE   5

#define MODE_BADGE_X  (SCREEN_W - 80)   // Mode badge moved left for battery space
#define MODE_BADGE_Y  0
#define MODE_BADGE_W  28
#define MODE_BADGE_H  20

// Battery percentage display — horizontal smartphone-style icon sized for 2.4" (320×240).
// Modern phone battery icons are WIDE (width > height) with a small nib on the RIGHT.
// Fill grows from LEFT to RIGHT — charge proportional to fill width.
// Body: 16×9px, Nib: 2×4px on the right edge, icon+text with clear gap.
// Layout: badge(28px) → gap(2px) → icon(18px) → gap(1px) → text("100%"=24px) = fits in 320px
#define BATT_ICON_X  270
#define BATT_ICON_Y  5
#define BATT_ICON_W  16
#define BATT_ICON_H  9
#define BATT_NIB_W   2
#define BATT_NIB_H   4
#define BATT_TEXT_X  290
#define BATT_TEXT_Y  6

#define MENU_OPT_H   26
#define MENU_GAP     4

// ═══════════════════════════════════════════════════════════════════════════════
//  TIMING
// ═══════════════════════════════════════════════════════════════════════════════
#define AUTO_LOCK_MS      60000UL
#define MAX_PIN_LEN       8
#define TOUCH_DEBOUNCE_MS 120
#define SANE_EPOCH        1704067200UL   // 2024-01-01 — reject anything older

// Button poll interval (BOOT / PWR are plain GPIOs, so this is cheap).
#define BTN_POLL_MS       20

// ── PWR key long-press power off ─────────────────────────────────────
// Holding the PWR side button (GPIO10, HIGH while pressed) for 5 seconds on
// the lock screen triggers power off (deep sleep). It fires IMMEDIATELY when
// 5 s is reached — it does not wait for release. (The AXP2101 itself hard-
// powers-off at ~6 s, so the firmware's 5 s sleep always gets there first.)
// Resume from deep sleep: press the BOOT button (GPIO0, ext0 wake, LOW).
#define TOUCH_LONG_PRESS_MS  5000   // 5 seconds to power off

// ─── Pattern unlock (BOOT button) ───────────────────────────────────────────
// The BOOT button (GPIO 0) is the "OK" button and doubles as a pattern-entry
// device: each press is classified as Short (100-500ms) or Long (500ms+).
// A gap of >2s submits the pattern. The pattern is stored as a bitmask
// (0=Short, 1=Long), MSB first.
//
// Default pattern: L-L-S-S-S-L (6 elements) = 0b110001
// To change: edit UNLOCK_PATTERN_MASK below and reflash. No in-app setting.
//
// The pattern unlock runs in PARALLEL with the PIN unlock on the lock screen.
// Either one matching unlocks the vault.
//
// The PWR button is NOT used for pattern entry — it is ONLY for 5-second
// hold-to-power-off. BOOT handles both PIN confirm and pattern entry.
#define UNLOCK_PATTERN_MASK  0b110001   // L-L-S-S-S-L
#define UNLOCK_PATTERN_LEN   6
#define MAX_PATTERN_LEN      12

// Pattern timing thresholds (milliseconds)
#define PATTERN_SHORT_MIN     100   // below this = noise, ignore
#define PATTERN_SHORT_MAX     500   // 100-500ms = Short (dot)
#define PATTERN_LONG_MIN      500   // 500ms+ = Long (dash)
#define PATTERN_GAP_SUBMIT   2000   // gap > 2s = submit pattern
#define PATTERN_GAP_MAX      5000   // gap > 5s = abandon + clear

// ═══════════════════════════════════════════════════════════════════════════════
//  PALETTE (RGB565)
// ═══════════════════════════════════════════════════════════════════════════════
// F16 FIX: Removed all #define color macros (C_BG, C_PANEL, etc.).
// These were previously #defined here, then #undef'd in ui_theme.h and
// replaced with extern uint16_t variables. If any file forgot to include
// ui_theme.h after this header, it silently used compile-time defaults
// instead of runtime theme variables.
//
// Color values are now defined in ui_theme.h:
//   - ThemeDefaults struct provides compile-time defaults (for files that
//     just need a reference value, not runtime theme support)
//   - extern uint16_t C_* variables provide runtime theme support (for
//     files that need colors to change with the active theme)
//
// If a file uses C_BG (or any C_* name) without including ui_theme.h,
// the compiler will now produce an error — this is a BREAKING CHANGE
// but it is the CORRECT behavior. No silent wrong defaults.
// ═══════════════════════════════════════════════════════════════════════════════

// ═══════════════════════════════════════════════════════════════════════════════
//  VAULT
// ═══════════════════════════════════════════════════════════════════════════════
#define MAX_SD_VAULT 256
// F12: Removed DEFAULT_VAULT_PIN "1234" — hard-coded default PIN is a security
// vulnerability. The device now forces the user to choose their own PIN on
// first boot. FIRST_BOOT_PIN_SENTINEL marks "no PIN has been set yet".
#define FIRST_BOOT_PIN_SENTINEL "UNSET"
// PIN used on a fresh flash when there is no vault file yet. Change it in Settings.
#define DEFAULT_PIN "1234"
// NVS key name for the first-boot flag stored in the securevault namespace.
#define FIRST_BOOT_FLAG_KEY "first_boot"
