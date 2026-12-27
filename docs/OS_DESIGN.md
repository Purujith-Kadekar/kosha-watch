# Watch OS design notes (captured now, built after the vault app is accepted)

## Structure
* One OS image (`os` partition) + app images in separate slots (`vault`, `voice`, `games` ...) — see `watch-os/` Step 0.
* Only one image runs at a time, so everything that must always work lives in the OS: clock/watch faces, AOD, notifications,
  reminders engine, BLE sync with the Ventuno Q, step counting, wake word. Apps are foreground only.
* Gestures everywhere: swipe up from bottom = Home (reboot into the OS, ~1 s), BOOT = watch face, top = control panel,
  left/right edge = back/forward inside an app. The vault app and the OS share one gesture/animation library.

## Screens
* Watch face (time from RTC + IST offset) <-> swipe pages: Reminders quick view, Steps, Weather-less glances fed by the Ventuno Q <-> App drawer.
* Always-on display: panel AOD mode (commands 0x49/0x4A), black background, dim time; OS draws one frame then lets the MCU sleep.
* Screen off by tapping the watch (QMI8658 tap engine, INT1 GPIO21) or covering it (FT3168 proximity, to be verified); wrist raise = wake (wake-on-motion).

## Shared services (go into `lib/`, linked by OS and every app)
touch (INT-driven), display (DMA flush, AOD), motion (tap/raise/steps), haptic (GPIO18), power (screen/CPU policy), audio (ES8311 + ES7210), svos (slots/home).

## Ventuno Q sync (Ubuntu, BlueZ, Bluetooth 5.3)
The watch is a BLE peripheral with one custom GATT service; the Ventuno Q (Python + bleak) connects when you are home.
Characteristics: time sync, reminders/tasks (Q -> watch, versioned JSON), notifications (Q -> watch), voice-note upload (watch -> Q, chunked, resumable),
transcript download (Q -> watch). All records carry a version + CRC; the watch keeps its own copy so it works offline.

## Voice
* ESP-SR WakeNet in the OS image; models in a new 1 MB `model` partition (taken from `littlefs`). ES7210 two-mic input, I2S shared with the codec.
* Listening window ~8 s after a wrist raise (battery). Wake word -> optional voiceprint check -> tier L1; vault/voice notes always PIN (L2).

## Partition changes the OS will need
`model` (1 MB, for ESP-SR) carved from `littlefs`; `os` may grow if ESP-SR + LVGL + BLE exceed 6 MB (check at link time).

## Contracts the vault app must keep so the OS can plug in
* `svosInit()` at boot, `svosGoHome()` for the bottom swipe and BOOT, shared NVS keys: theme, time zone, haptics, sounds, brightness.
* The backend interface (`ux_backend.h`) is the only thing the UI knows — the OS reuses the same screens, theme and navigation code.


## Implemented in the vault app (2026-12) — reuse these in the OS as-is
* **Portrait canvas**: 410x502 native, no rotation (`ux_theme.h` UX_W/UX_H). The flush is a straight
  `drawBitmap` (no transpose) — that head-room is what makes 60 Hz animations affordable.
* **60 Hz pipeline**: LVGL task yields for exactly `lv_timer_handler()`'s suggested sleep (ux_port.cpp),
  `LV_DEF_REFR_PERIOD 16`. `ux_port_fps()` measures real fps for the serial log.
* **Gesture/nav engine** (`ux_nav.cpp`): edge-swipe back/forward with finger tracking; commit at 28 %
  or 0.35 px/ms; settle 90-240 ms ease-out. Unlock = slide-up, lock = slide-down. Same engine will
  drive OS page swipes.
* **Tap-vs-scroll gate** (`ux_tappable()` in ux_widgets.cpp): a tap only fires if the finger moved
  < 14 px AND no ancestor scrolled (4 px elastic-snap tolerance). Verified by automated tests.
* **Control panel** (`ux_panel.cpp`): pull-down sheet on lv_layer_top, drag-to-open/close with a
  40 %-commit rule, backdrop tap-to-dismiss. Tiles: Bluetooth, Lock, AOD, brightness slider,
  Dashboard/AP/Settings chips. The OS replaces the tile contents, not the mechanism.
* **AOD** (`ux_port_aod_*`): dim clock on the top layer at `AOD_BRIGHTNESS` (0x0A), 1 fps tick.
  Screen-off policy: PowerManager OFF -> AOD (if enabled) -> touch/button wakes.
* **Mode switching**: the ORIGINAL deferred two-step state machine (TEARDOWN_OLD -> INIT_NEW, one
  loop apart, 5 s timeout) now lives in `uxRuntimeTick()`. APModeManager owns BLE suspend/restore
  internally (never call `ble->end()` yourself). Dashboard = `serialProto.begin/end`.
* **Haptics** (`haptic_manager.cpp`, GPIO18): patterns Tick/Click/Back/Ok/Error/Lock, FreeRTOS-timer
  driven, master toggle in Settings (NVS `ux_haptics`).
* **Lock screen**: SCRAMBLED keypad (Fisher-Yates over esp_random, every build of the page),
  wrong-PIN shake, lockout countdown. Keypad grid: 3x3 + [back, 0-slot digit, OK], y=240..500.
* **Auto-lock**: counts REAL input only (touch/buttons via `uxRuntimeNoteActivity`), not animation
  activity — animations no longer keep the vault unlocked.
* **IST everywhere**: single `now()` (UTC + UX_TZ_OFFSET_MIN=330) feeds the lock clock, title bars,
  AOD clock and time bar. TOTP keeps raw UTC. The "two different clocks" bug cannot come back.

## OS build order (agreed)
1. Slot/table plumbing (`watch-os/` step 0) with the vault as the first app image.
2. OS shell: watch face (BOOT button), swipe pages (reminders/steps/app drawer), bottom-swipe Home.
3. AOD + tap-to-sleep (QMI8658 tap engine) + raise-to-wake.
4. Ventuno Q sync service + reminders/notifications UI.
5. ESP-SR wake word + tiered unlock (voice match -> L1; vault stays PIN/L2).
