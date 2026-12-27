# SecureVault + Watch OS — roadmap (single source of truth)

Status legend: [x] done  [~] partly  [ ] to do.   "R-n" = a requirement you gave me.

## 0. Where we are
* Power/battery rework done (screen dim/off, BLE modem sleep, codec off, PMU power-off, new % estimator) — not yet verified on the watch.
* New LVGL UI exists (build env `ux`): lock screen, vault list, entry detail, pairing prompt. It is LANDSCAPE and has
  no Settings / Dashboard / AP mode / lock button. The old UI (env `waveshare-amoled-206`) still has the full feature set.
* IST time bar fixed (RTC = UTC, display = UTC+5:30). RTC setter sketch + haptic motor test sketch written (`tools/`).

## 1. Requirements (grouped, nothing dropped)
**Look & feel — vault app**
* R-1 Portrait (410x502), worn portrait. Keep the current theme (you like it).
* R-2 60 Hz fluid animations; faster back/forward; back swipe must not need to be slow.
* R-3 Scrolling faster, kinetic; scroll must NOT open an entry by accident (tap vs scroll).
* R-4 Keypad digits scrambled every time the app opens.
* R-5 No back/show buttons: tap to reveal, edge swipes to navigate (done, to re-do in portrait).
* R-6 Time bar must show IST (done). Check corner clipping once portrait is built.
**Functions the redesign dropped (must be restored, redesigned)**
* R-7 Settings, Dashboard (USB) mode, AP (WiFi) mode, manual Lock, working auto-lock.
* R-8 Control panel: swipe down from the top (Bluetooth on/off, Dashboard, AP, brightness, Lock, Settings ...).
* R-9 Add / edit / delete / favourite entries, search (needs an on-screen keyboard).
* R-10 Remove the (31 char) limit on password/entry names; later update the Electron web app to match.
**Hardware feel**
* R-11 Haptics on open / back / select (motor exists on GPIO18).
* R-12 Best possible touch handling (smooth, low latency).
* R-13 Battery: about one full day, accurate %.
**Watch OS (after the vault app is accepted)**
* R-14 Vault is an app; swipe up from the bottom = Home; BOOT = watch face.
* R-15 Watch faces (time from RTC), swipe pages with widgets (reminders quick view ...), synced from the Ventuno Q.
* R-16 Always-on display (black, low light); hit/tap the watch = screen off (Apple-Watch style).
* R-17 Voice: official Espressif wake word + voice check. Verified voice = full watch; otherwise only watch face + reminders/tasks, never vault or voice notes.
* R-18 Apps: Voice Notes / Second Brain (record -> BLE -> Ventuno Q -> transcript back), Reminders & Tasks (always running, notifications), games, steps.

## 2. Facts found (they shape the plan)
| Topic | Finding | Consequence |
|---|---|---|
| Haptic motor | Schematic: GPIO18 -> R12 -> Q1 -> motor. Not in Waveshare's pin table, never used by their code. | Haptics are possible. `tools/haptic_test` confirms polarity/strength first. |
| Always-on display | CO5300 has real AOD commands: AOD on `0x49`, off `0x48`, AOD brightness `0x4A`, idle `0x39`. | True panel-level AOD; the MCU can sleep while the panel shows the frame. |
| Tap / raise / steps | QMI8658 has tap detection, wake-on-motion and a pedometer (SensorLib), INT1 = GPIO21. | "Hit the watch = off", wrist-raise wake, step counting in hardware, can wake the ESP from light sleep. |
| Touch chip | FT3168 has gesture (0xD3) and proximity (0xB0) registers, INT on GPIO38. | Interrupt-driven touch; maybe hardware palm-cover detection. Report-rate register to be verified on the device. |
| Wake word | Your backup's `model` partition holds ONE official model: `wn9_nihaoxiaozhi_tts`. ESP-SR also offers official English words (Hi ESP, Alexa, Computer, Hey Buddy, Sophia ...) and a custom-word model. | Wake word is available. Needs a `model` partition in our table. |
| Voice identity | ESP-SR does NOT identify the speaker (speaker-independent, trained on ~500 voices). | "Same voice" needs a separate voiceprint stage (see 4.9). |
| Name limit | `char site[32]` (31 chars), user/pass 48. Records on the card are variable JSON. | Raising buffers is safe for the existing `vault.db`. "Unlimited" is not possible with fixed buffers; 128+ is. |
| Auto-lock | Default is 60 s in code, so "never locks" has another cause. | Add own activity tracking + logging, explicit Lock, lock-on-screen-off option. |
| Time | RTC holds UTC (2FA correct); time bar showed raw UTC. | Fixed: display = UTC + 330 min (`UX_TZ_OFFSET_MIN`). |
| Flash map | 32 MB table is fully used (littlefs ends at 0x2000000). | A 1 MB `model` partition (for wake word) must come out of `littlefs` (5.9 MB). |

## 3. Work order
### Phase 1 — finish the vault app (you test it, then we start the OS)
1. **Portrait + gestures + animation engine** (R-1,2,3,4,5,6)
   - Re-layout for 410x502; native orientation means no transposing in the flush (faster).
   - Tap-vs-scroll state machine (4.2); scrambled keypad (4.3); faster back (commit at 22 % or 0.30 px/ms), 180-220 ms transitions, touch gain.
   - 60 fps pipeline work (4.1) + on-screen FPS counter to measure.
2. **Control panel + lock** (R-7,8): pull-down panel, Lock tile, PWR short = lock + screen off, auto-lock fixed and configurable.
3. **Settings + Set Time** (R-7): PIN change (warns while PIN is 1234), auto-lock, screen timeout, brightness, haptics, sounds, theme, time zone, Bluetooth bonds, screen edge, about/battery/diagnostics, factory reset.
4. **Keyboard + add/edit/delete/search** (R-9,10): on-screen keyboard page, bigger buffers, JSON budget check, serial-protocol limits.
5. **Dashboard mode + AP mode** (R-7): port the existing managers behind the control panel, mode-switch progress UI, auto-off timers.
6. **Haptics** (R-11) via GPIO18 patterns hooked to open/back/select/error/lock.
7. **Battery pass** (R-13): measure, then light sleep (4.7).
8. **Acceptance**: you test; we fix; vault app declared done.

### Phase 2 — shared platform pieces (built once, used by the OS and every app)
* Touch service (interrupt-driven), display service (DMA-overlapped flush, AOD), motion service (tap/raise/steps), haptic service, power service. These live in `lib/` so every app slot links the same code.

### Phase 3 — Watch OS
* Home gesture + BOOT -> watch face; watch faces; widget pages; Ventuno Q BLE sync; reminders engine; AOD + tap-off; voice wake + tiers; then Voice Notes, Reminders UI, games, steps. Details: `docs/OS_DESIGN.md`.

## 4. Design notes
### 4.1 60 Hz
QSPI at 80 MHz x4 moves ~40 MB/s: a full 410x502 frame is 411 KB = ~10.3 ms, so 60 fps (16.7 ms) leaves ~6 ms for rendering.
Software LVGL cannot redraw a whole text-heavy screen that fast on an ESP32-S3, so:
1. native portrait (no transpose) + CPU boost to 240 MHz only while a finger is down or an animation runs;
2. DMA-overlapped flush (render the next strip while the previous one is on the wire);
3. page transitions use cached page bitmaps (PSRAM) blitted with byte-swap straight into DMA buffers (the part that must hit 60);
4. lighter styles during motion (no gradients/AA-heavy shapes while animating);
5. FPS counter on screen. Targets: transitions 60 fps; list scroll >= 45 fps. I will report the measured numbers, not promises.
### 4.2 Tap vs scroll
A tap is accepted only on RELEASE and only if: moved < 10 px, press < 450 ms, no scroll started, the list was NOT already moving when the finger landed
(touching a gliding list stops it and is never a tap), and > 150 ms since the last scroll ended. Pressed-state visuals appear only after 90 ms of stillness,
so a scroll never flashes a row. Test: 100 scripted jittery swipes -> 0 accidental opens.
### 4.3 Scrambled keypad
Digits are shuffled with the hardware RNG (`esp_random`) when the lock page is built (every app open and every lock) and again after a wrong PIN.
Only the layout changes; the PIN is the same digits. Dots show length only. Key highlight is the sole visual feedback.
### 4.4 Control panel (top edge pull-down) and edge map
Top 24 px = control panel (follows the finger, snaps open/closed). Left edge = back, right edge = forward, bottom edge = Home (OS, Phase 3; in the vault app alone it opens
the control panel's Lock/Settings until the OS exists). Tiles: Bluetooth, Dashboard, AP, Brightness, Lock, Settings, Haptics, Sound, AOD (OS).
### 4.5 Dashboard / AP mode
Re-use `network_manager`, `serial_protocol`, `ap_mode_manager` and the mode-switch state machine. AP mode exposes the vault over WiFi, so: off at every boot, explicit tile,
auto-off after 10 min, only while unlocked, passphrase shown on screen. WiFi AP costs ~100 mA — never left on by default.
### 4.6 Haptics (GPIO18)
LEDC PWM (strength control) + a patterns table: tick (key), select, open, back, success (double), error (triple), lock. Runs in its own tiny task; never blocks the UI.
Hooked to UI events through the same backend interface as the beeps, so the OS and every app share it.
### 4.7 Battery (target ~1 day)  — ESTIMATES, to be measured
| Part | Typical | Notes |
|---|---|---|
| Screen on, 2 min/hour | ~4 mA avg | ~130 mA while on |
| ESP32-S3 with automatic light sleep + BLE modem sleep | 2-3 mA | needs the PM option + USB handling |
| Same without light sleep at 80 MHz | ~18-20 mA | what we have today when the screen is off |
| AOD (panel mode, mostly black) | 3-8 mA | unknown until measured |
| IMU wake-on-motion + PMU | < 0.5 mA | |
| Wake word listening ALL the time | 25-40 mA | would alone cap the battery at ~17 h -> so listen only for ~8 s after a wrist raise |
=> with light sleep ~12-15 mA = 40+ h; without it ~25-28 mA = ~22 h.
### 4.8 Name length
Raise `site` 32 -> 128, `user` 48 -> 128, `pass` 48 -> 192 (confirm), check the 2048-byte record JSON budget (raise to 3072 if needed), update the serial protocol limits and the
Electron web app validation. The UI already marquee-scrolls long names.
### 4.9 Voice unlock (honest version)
* ESP-SR gives wake-word detection only. A voiceprint (speaker embedding) is a second model and is convenience-grade, not security-grade (a recording can fool it).
* So: three tiers. L0 locked: watch face + glances. L1 voice-verified (or PIN): reminders/tasks/notes lists. L2 PIN only: Vault and Voice Notes. The vault ALWAYS needs the PIN.
* Listening runs in short windows (wrist raise / tap), never continuously (battery).

## 5. Decisions I need from you
1. Portrait fixed (no auto-rotate), with an optional 180-degree flip setting — OK?
2. BOOT becomes "Home / watch face" everywhere (the old BOOT-pattern unlock is dropped, scrambled PIN replaces it) — OK?
3. Keep AP mode, but off at boot with auto-off — OK?
4. Name limits: site 128 / user 128 / password 192 — OK, or different numbers?
5. Voice tiers as in 4.9 (vault always PIN) — OK?
6. Wake word: start with the official "Hi ESP" (English) or keep "Ni hao Xiaozhi"? (a custom word is possible later)
7. Time zone: fixed IST now, selectable in Settings later — OK?

## 6. Risks / limits
* I cannot measure frame rate, current or touch latency here; every number marked estimate is checked on your watch.
* 60 fps for ALL motion may not be reachable with software rendering; transitions are the priority.
* Light sleep + USB + BLE together is delicate; it is done last, behind a switch.
* Voiceprint accuracy and anti-replay are limited; hence the tier design.
