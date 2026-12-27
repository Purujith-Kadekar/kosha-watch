# This build — what changed (portrait round)

Build the same way as before:

```
pio run -e ux -t upload          # new portrait UI
pio run -e waveshare-amoled-206 -t upload   # original UI (unchanged fallback)
```

## v5.7.1 — device-build fix for the AP/Dashboard/QR pages

`src/ux_modeinfo.cpp` (new in v5.7) had never been compiled by the device
toolchain — the host harness had excluded it, and `pio run` died on it — so
three errors and one runtime bomb shipped:

* **`static` VLA** — `static uint8_t qrData[qrcode_getBufferSize(QR_VERSION)]`
  is illegal (runtime-sized); the old `qr_display.cpp` used a stack VLA. Now a
  stack VLA again (137 B for QR v4), exactly like the old firmware.
* **`lv_canvas_set_px_color`** — LVGL 8 name; in 9.2.2 it is
  `lv_canvas_set_px(obj, x, y, color, opa)`.
* **`lv_obj_set_style_letter_space`** — renamed to
  `lv_obj_set_style_text_letter_space` in v9.
* **172 KB canvas buffer overflow (silent)** — the QR was rendered 1 px per
  module into a 37x37 canvas but declared as 333x333: LVGL would have blended
  ~216 KB out of a 2.7 KB static buffer. The QR is now drawn into a 41x41
  canvas (33 modules + 4-module quiet zone, 3.4 KB) and upscaled ~7x by the
  image widget (nearest-neighbour, `antialias=false`), so module edges stay
  crisp and nothing overflows.
* **`LV_DRAW_SW_SUPPORT_RGB565A8` was 0** — a *scaled* RGB565 image is
  internally converted to RGB565A8 by `lv_draw_sw_img`; with the flag off,
  `lv_draw_sw_transform` silently no-ops and the renderer blends uninitialized
  memory (garbage stripes on the QR page — caught by re-decoding the harness
  screenshot). Now `1` in `include/lv_conf.h`.
* Dropped three unused heavyweight includes (`session_context.h`,
  `vault_manager.h`, `ble_keyboard_manager.h`) that dragged Arduino/NimBLE
  headers into the file for nothing; added `<cstring>` (memset was coming
  transitively from Arduino.h).
* `ricmoo/QRCode` pinned to the exact `0.0.1` release (was `^0.0.1`):
  functionally identical to master, and identical to the copy the host harness
  builds (`tools/ux_harness/stubs/ricmoo_qrcode/`), so harness QR screenshots
  verify the device encoder.

**Process fix so this cannot recur:** `ux_modeinfo.cpp` is now compiled and
render-tested by the host harness (stub `APModeManager`/`SerialProtocol` in
`tools/ux_harness/stubs/modeinfo_deps/`, vendored encoder, `uxRuntimeSerial()`
shim in `host_shim.cpp`). `tools/ux_harness/verify_qr.py` re-decodes the QR
from the screenshot — build, run, verify:

```
cd tools/ux_harness
make LVGL_DIR=<lvgl 9.2.2 checkout> -j4 && ./harness && python3 topng.py
python3 verify_qr.py        # QR == expected WIFI: string, geometry, quiet zone
```

## 0. v5.7 — settings round (previous)

### 12-hour clock (new setting)
Settings > Clock has **12-hour / 24-hour** chips. 12-hour mode shows AM/PM in a
smaller font next to the digits everywhere: title-bar clock, the big lock-screen
clock, the control-panel clock and the AOD clock. One shared formatter
(`ux_format_time`) formats them all, so they can never disagree. Persisted in
NVS (`ux_time12h`); flipping it repaints every visible clock instantly.

### Time zone (new setting)
Settings > Clock also has a **UTC offset stepper** (- / +, 30-minute steps,
UTC-14:00..UTC+14:00). The RTC keeps UTC (TOTP needs it); display time is
UTC + offset. Replaces the compile-time IST constant. Persisted (`ux_tzmin`).

### Screen timeout (new setting)
Settings > Screen timeout: how fast the display dims when idle
(15 s / 30 s / 1 min / 2 min / 5 min). The PowerManager takes the new value
immediately. Persisted (`ux_timeout`).

### Restored from the old firmware
* **Change PIN** — full 3-step dialog on the scrambled keypad (current PIN ->
  new PIN -> confirm), wrong-PIN and mismatch handling, PINs wiped from memory
  afterwards. Re-encrypts the vault through VaultManager::setPin.
* **About** — version, entry count, capacity, crypto (AES-256-GCM, PBKDF2),
  board/display rows. (Pushed page now, not a mode-menu screen.)
* **Factory reset** — with a **confirmation dialog** (red ERASE button +
  Cancel). The old firmware wiped on a single tap; on a touch watch that is one
  accidental tap from disaster.
* **Sunlight theme** (4th theme) — light surfaces, near-black text, darkened
  hues for contrast. Fully readable in direct sun, like the original.
* **Auto-lock full range** — 15 s / 30 s / 1 min / 2 min / 5 min / Never
  (the previous UI had dropped 30 s and 2 min).

### Bug: Bluetooth symbol overlapped the title
The Bluetooth dot sat at a fixed x INSIDE the title marquee's span, so it drew
over long titles. It now lives in the LEFT cluster (battery icon + percent +
dot), laid out from MEASURED font widths: left cluster 110 px, clock 116 px
(digits up to 61 px + 39 px AM/PM), title gets what is left. Nothing can
overlap at any battery %, clock format or title length.

### Bug: theme switch did not fully repaint
`ux_theme_set` reset+rebuilt the shared styles but never told LVGL the styles
changed, so an already-built screen kept parts of the OLD palette (harness
caught it: Sunlight applied only halfway). Now `lv_obj_report_style_change(NULL)`
forces every object to re-read its styles.

### Bug: settings chip rows overflowed off-screen
4 theme chips / 6 auto-lock chips are wider than the content width; the row
pushed "Sunlight" to x 525 (off the 410-px canvas) — untappable. Chip rows now
wrap (`LV_FLEX_FLOW_ROW_WRAP`).

### Verification
Host harness: 61 screenshots; all 19 interaction tests PASS (search flow,
change-PIN 3-step dialog driven by real keypad taps, 12h/24h toggle, theme
switch incl. Sunlight, factory-reset confirm + cancel, tap-vs-scroll, keypad
scramble). Pixel-level checks pass (dialog content, red ERASE pill, Sunlight
light background, BLE icon inside the left cluster, glass corners empty).
Device-only files syntax-checked clean against the Arduino/IDF stub set.

# Previous rounds

Build the same way as before:

```
pio run -e ux -t upload          # new portrait UI
pio run -e waveshare-amoled-206 -t upload   # original UI (unchanged fallback)
```

## 0. v5.6 — 60 FPS + fixes round (this one)

### 60 FPS everywhere (the big one)
The old build rendered at ~15-20 fps. Root cause was NOT the CPU budget: the
panel flush busy-waited the CPU through every pixel (`spi_device_polling_end`)
inside `lv_timer_handler()`, and every pixel was byte-swapped by hand into
2 KB DMA chunks. Frame time = render + wire time, serialized. Fixed with the
pattern from Espressif's official LVGL performance guide and the LVGL porting
docs (sources: github.com/espressif/esp-bsp esp_lvgl_port/docs/performance.md,
lvgl.io docs "Setting Up Your Display(s)"):

* **Async DMA flush**: `flush_cb` queues ONE `spi_device_queue_trans()` for the
  whole strip and returns immediately; LVGL renders the next strip into the
  second buffer while the first is still on the wire. `flush_wait_cb` blocks on
  the ISR-fed completion queue (no CPU spin). This render/wire overlap is what
  buys the frame rate.
* **Zero-copy flush**: `LV_COLOR_16_SWAP 1` makes LVGL's renderer output
  big-endian RGB565 directly (the CO5300 wire order), so DMA streams straight
  out of the LVGL draw buffer. No per-pixel swap, no staging copy, no
  1024-px chunk loop (whole strip = 1 transaction; GDMA has no 4092 B cap).
* **Draw buffers in INTERNAL SRAM** (your hunch was right): 2 x (410x32) =
  52.4 KB, double-buffered — Espressif's measured tables put PSRAM draw
  buffers at roughly half the frame rate. If SRAM is too fragmented the port
  degrades to 24/16-line strips before ever falling back to PSRAM.
* **CPU 240 MHz** (was 160): sdkconfig now boots at max; the power manager's
  active state matches (still drops to 80 MHz with the screen off, on battery).
* Touch is sampled at **100 Hz** on its own timer (indev read timer), so fast
  flicks are never missed between frames any more.

Expected result: 55-60 fps while scrolling/swiping (the old ~15-20), visible
as `ux_port_fps()` in the serial log.

### Swipe back/forward: fast flicks now work
Two fixes: (1) the 100 Hz input sampling above — a quick flick used to land
between 15 fps frames and never register; (2) the gesture engine now also
**activates on velocity** (> 0.45 px/ms) instead of only after 4 px of drag,
commits at a gentler 0.25 px/ms release velocity or 28 % width, and the settle
animation runs 70-180 ms (was 90-240 ms+). Swipe feels instant now.

### Control center: not jittery any more
Same 60 fps pipeline, plus: the sheet drag now has a real velocity estimate —
a quick flick down opens (and up shuts) instead of snapping back because the
finger lifted before the 40 % position rule. Open 190 ms / close 150 ms.

### Bluetooth tile: Off / On / Paired
The tile only knew `bleEnabled()`. It now shows **"Bluetooth Paired"** (accent)
while a host is actually connected over HID — the state you need to see before
typing — "Bluetooth On" when advertising but not connected, "Bluetooth Off"
(greyed) when disabled.

### Brightness: no more dim-then-jump
`PowerManager::noteActivity()` restored the compile-time `PANEL_BRIGHTNESS`
(0xB0) after auto-dim instead of what you set on the slider. Brightness is now
persisted (`ux_bright` in NVS), applied at boot, and un-dim restores YOUR
value. (power_manager.h gets a `setUserBrightnessFn` callback; ux_runtime
registers it.)

### Status bar: clock one line, nothing under the glass
* The clock label had width 66 with wrap on — wide times ("10:59") wrapped to
  two lines. Now one line always (`LV_LABEL_LONG_CLIP`), full 106 px slot.
* Battery/clock insets moved OUT to the safe inset (was safe-16, under the
  arc), and the default glass radius/safe-area went 56->64 / 44->52 to match
  the real glass. Lock screen status row uses the same inset.
* Marquee title slot narrowed 100->92 so the clock never collides.

### Vault search (like the old firmware, but better)
A magnifier chip sits BEFORE the "All" filter chip. Tap it: the chip row is
replaced by a search bar + result count, and a compact QWERTY keyboard slides
up from the bottom (3 rows of 36 px keys + bottom row: ?123/symbols page,
backspace, and a big **Hide** button). Typing filters live — case-insensitive
across site / username / URL / notes / cardholder, with starts-with ranked
above contains, favourites and A-Z within each group. **Hide** drops the
keyboard and leaves the filtered list scrollable so you can tap the entry you
wanted; tapping the bar brings the keyboard back; the X exits search.
Opening a result auto-hides the keyboard (it would otherwise float over the
detail page). Verified in the host harness: typing "git" via real key taps
filters 14 -> 1 entry, hide/restore/backspace/exit all pass, plus pixel-level
screenshot checks.

### Verification
Host harness: 52 screenshots, all interaction tests PASS (tap-vs-scroll,
search flow, panel, keypad scramble). Device-only files (co5300_qspi.cpp,
ux_port.cpp, ux_runtime.cpp, ux_modeinfo.cpp, power_manager.cpp) syntax-checked
clean against an Arduino/IDF stub header set (no toolchain in this sandbox —
flash to confirm on hardware).

# Previous portrait round

Build the same way as before:

```
pio run -e ux -t upload          # new portrait UI
pio run -e waveshare-amoled-206 -t upload   # original UI (unchanged fallback)
```

## 1. PORTRAIT (the big one)
The UI now renders **410 x 502 native portrait** — no rotation, no transpose.
Because the flush is a straight `drawBitmap`, the CPU budget that used to go
into transposing pixels now goes into animation. Every screen was re-laid-out
for the tall canvas: lock (clock on top, keypad below), vault list, detail,
settings, control panel, pairing, AP/dashboard info pages.

## 2. Feel
* **60 Hz pipeline**: the LVGL task sleeps exactly as long as
  `lv_timer_handler()` asks (16 ms grid). `ux_port_fps()` prints the measured
  rate to Serial.
* **Faster back/forward swipe**: the page grabs after 6 px, commits at 28 %
  of the width (was 38 %) or a light flick (0.35 px/ms, was 0.55), settle
  animation 90-240 ms ease-out (was up to 350 ms).
* **Scrolling**: grab after 4 px, longer momentum glide, kinetic chips row.
* **Tap vs scroll — fixed properly**: every tappable goes through a gate
  (`ux_tappable`): the action fires only if the finger moved < 14 px AND no
  parent list actually scrolled (4 px tolerance for elastic snap-back).
  Scrolling over rows can no longer open an entry. Verified by automated
  tests in the host harness (3/3 PASS, repeated runs).

## 3. Lock screen
* **Keypad scrambles on every build** of the page (every lock, boot, wake):
  Fisher-Yates over the hardware RNG, all ten digits including 0.
* Wrong PIN: shake + error haptic. Lockout countdown as before.
* Status row (battery %, charging bolt, Bluetooth) top corners.

## 4. Haptics (GPIO18)
New `haptic_manager.cpp` with distinct patterns: Tick (digits/chips), Click
(opening), Back (double-tap light), Ok (unlock), Error (long), Lock. Master
toggle in Settings (stored in NVS). Driven by a FreeRTOS timer — never blocks
the UI.

## 5. Control panel — swipe down from the top edge (phone-style)
* Drag it down / flick to open; drag up, tap outside, or swipe up to close
  (40 % commit rule, spring animations).
* Tiles: **Bluetooth on/off**, **Lock now**, **Always-on display on/off**,
  brightness slider, **Dashboard mode**, **AP mode**, **Settings**.
* Works on top of every page, including the lock screen.

## 6. AP mode + Dashboard mode — the ORIGINAL mechanism, strictly
The mode switch is a verbatim port of `UiController::processModeSwitch()`:
* Tapping a tile only **records the request** (`setMode` -> pending + state).
* `uxRuntimeTick()` runs the deferred two-step machine:
  **TEARDOWN_OLD** (serialProto.teardownSecureSession+end for Dashboard;
  APModeManager::stop() for AP — which restores BLE *itself*), set neutral
  BLE, 5-second safety timeout, then **INIT_NEW** on the next loop pass
  (serialProto.begin / APModeManager::start), pushing the AP_INFO /
  DASHBOARD_CODE page on success.
* No double `ble->end()` / `ble->resume()` anywhere — APModeManager owns the
  radio handoff (suspendBLE/restoreBLE), exactly as the original firmware.

## 7. Time
One single `now()` (RTC-UTC + 330 min) feeds the lock clock, title bars, AOD
clock and the time bar — they can no longer disagree. TOTP keeps raw UTC.
The RTC-setter sketch is your tool for the hardware clock (below).

## 8. Power / battery
* Always-on display: black + very dim clock (`AOD_BRIGHTNESS 0x0A`), 1 fps
  tick, entered when the screen-off timer fires (if enabled in Settings).
  Any touch/button wakes the full UI.
* PWR short press = lock + screen off. PWR hold 5 s = PMU power-off.
* Auto-lock counts **real input only** (touch/buttons) — animations no longer
  keep the vault unlocked (that was the "it doesn't auto-lock" bug).
* Loop slows to 50 ms while dark; CPU slows on battery as before.

## 9. Vault
Entry names (site) raised from 31 to **63 chars** — wire protocol, storage
and SD-load are all `sizeof`-driven, so the Electron app can send long names
immediately.

## 10. Tools
* `tools/rtc_setter/rtc_setter.ino` — the EXCLUSIVE RTC setter. Flash it
  (Arduino IDE, ESP32S3 Dev Module, USB CDC on boot), then over Serial
  115200: `set 2026-12-01 18:42:00` (IST) or `setutc ...`, `epoch ...`,
  `build`, `show`, **`verify`** (60 s drift check), `tz`, `help`.
  For second-exact setting run `python tools/rtc_setter/set_rtc_from_pc.py
  COM5` (pyserial). Then re-flash the vault firmware.
* `tools/ux_harness/` — host test harness that runs this exact UI on a PC
  against fake vault data. This round it produced 46 portrait screenshots
  and the tap-vs-scroll automated tests (all PASS).
  `docs/OS_DESIGN.md` + `docs/TODO.md` record everything for the watch-OS
  phase.

## 11. Build fixes (this patch)
* `ux_lock.cpp`: `esp_random()` include corrected to `<esp_random.h>` —
  `esp_system.h` no longer exports it on Arduino-ESP32 3.x / ESP-IDF 5.x.
* `board_config.h`: `#undef BOOT_PIN` before our definition (the Arduino
  core's esp32-hal.h also defines it → redefinition warning on every file).
* `vault_manager.cpp`: removed 106 trailing NUL bytes that shipped in the
  file ("null character(s) ignored" warning); `lastSaveError()` no longer
  returns a pointer to a destroyed local (copies into a member buffer —
  real UB fix, callers in serial protocol / web server use the string
  immediately).

## Known not-done (next round, after your hardware test)
* On-device PIN change + set-time entry UI (until then: Serial `T<epoch>`
  or the rtc_setter sketch).
* Add/edit/delete/search + on-screen keyboard (names already support 63).
* Watch OS itself (boot into it, watch faces, BOOT button, wake word,
  Ventuno Q sync) — design captured, starts after the vault app is accepted.
