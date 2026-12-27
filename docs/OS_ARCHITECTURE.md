# WatchOS 7.0 — architecture

WatchOS is a **layer on top of your tested v6.7 UX firmware**. Nothing of the vault, LVGL port, power, BLE HID or
settings code was rewritten; the OS adds a kernel, a shell and apps, and hosts the vault UI as one app.

```
 ┌────────────────────────────── apps (src/apps) ───────────────────────────────┐
 │ Vault(adapter)  Tasks  Voice notes  Clock  2048  Setup                       │  WatchApp: create/resume/suspend/destroy
 ├──────────────────────────── shell (src/os/shell_*) ──────────────────────────┤
 │ watch face + glance pager · launcher · PIN pad · banners · alarm overlay     │  LVGL, UI task only
 ├──────────────────────────── kernel (src/os/os_*) ────────────────────────────┤
 │ apphost · events · security · unlock chain · alarm engine · time · storage   │  pure logic, host-tested
 │ timers · core glue (boot/service/lock/home/gestures)                         │
 ├────────────────────────────── services (src/services) ──────────────────────┤
 │ ventuno_link · frames · task_mirror · widget_store · ops_queue · voice_notes │  pure logic + 2 device bindings
 │ ventuno_ble (NimBLE)   mic_es7210 (adapter + seam)                           │
 ├───────────────────────── your v6.7 firmware (unchanged) ─────────────────────┤
 │ UxBackend · ux_nav · ux_port (LVGL task) · PowerManager · BLE HID · SD · RTC │
 └───────────────────────────────────────────────────────────────────────────────┘
```
Everything above the last box is written against `os/os_port.h` only (clock, RNG, mutex, log, bulk alloc), which is why
the **same sources run on the host** for the logic tests and the LVGL UI harness.

## Threads (the contract)
| Task | Runs | May touch LVGL? |
|---|---|---|
| NimBLE host task | `ventuno_ble` callbacks → `ventunoLink.rx*()` | **No**. Only copies bytes into a 48-slot ring. |
| Arduino loop task | `os_service()` → CRC, JSON, flash, ACKs, alarm poll, voice pump, ops flush | **No**. Posts `OsEvent`s. |
| LVGL/UI task | `os_ui_tick()` under `ux_port_lock()` → event pump, unlock chain, banners, alarm overlay | Yes |

`os_events_post()` is callable from anywhere; `os_events_pump()` runs only on the UI task, so subscribers may use `lv_*`.
`os_service()` runs **every loop pass even with the panel dark** (alarms, link and uploads don't depend on the screen).

## Navigation model
The vault's `ux_nav` stack is kept; I added a **floor** (`ux_nav_set_floor`) — pages below it are shell pages that
`unlock_to`/`lock_to` never delete — and a **pop hook**. So:
```
locked:          [Face]
unlocked:        [Face, Launcher]              (Face stays below, hidden)
app foreground:  [Face, Launcher, AppRoot, …]  floor = 2
```
* Vault unlock/lock keep working unmodified inside the app; popping the app's root page (edge-swipe back) stops the app.
* **The dashboard** (pull-down: AP mode, vault settings, lock…) is **Vault-only** — `ux_panel_set_gate(os_panel_allowed)`; on the face, launcher and every other app the top-edge pull does nothing.
* **Home** = swipe up from the bottom edge (30 px band inside apps, 150 px on face/launcher) → `os_home()`.
* **Lock** = control-panel "Lock now", PWR key, standby, or the re-lock timer → `os_lock_device()`: app stopped, vault closed,
  device PIN required again.

## App lifecycle & guarantees (`os_apphost.h`)
`launch → create → resume → … → suspend → destroy`. One foreground app. On stop the host removes the app's event
subscriptions and LVGL timers (registered through `AppCtx`) and (device) logs a heap-delta warning. **Honest scope:**
lifecycle isolation, not memory protection — one address space, no MMU. Secrets stay in VaultCore.
Verified: 150 launches/stops across all six apps leak **0 bytes** (`tools/os_harness`).

State that must outlive an app lives in the kernel: stopwatch/timer (`os_timers`), alarms, link, voice upload.

## Adding an app
1. `class MyApp : public WatchApp` — `info()`, `create(AppCtx&)` returns a page from `os_app_page("Title")`.
2. Use `ctx.timer()` / `ctx.subscribe()` (auto-released). Never rebuild a list from inside its own tap handler: set a
   dirty flag and rebuild in a timer (see `app_tasks.cpp`).
3. Add one line to `src/apps/apps_all.cpp`.

## Boot sequence (`uxRuntimeBegin`, `OS_ENABLED=1`)
`ux_theme_init` → storage roots (`/littlefs`, `/sd`) → RTC as the UTC source → `os_boot()`:
device-PIN record → alarm fired-set → `ventunoLink.begin()` (loads last-good snapshot/widgets, re-applies unsent ops) →
voice notes (resumes interrupted uploads) → app registry → `ux_nav_init`/panel/status → **Face as root**.

## Alarms (`alarm_engine.h`)
Rings when `local now ≥ next` **once per (alarm id, next)** — the pair is persisted *before* ringing, so a missing board
or a reboot cannot re-ring it. ≤15 min late still rings; later is reported once as "missed". A repeating alarm that
rang asks the board for a resync so `next` advances. Alarms only fire while the CPU runs (screen dark is fine; **deep
sleep/power-off is not** — see SECURITY.md "RTC INT").

## Voice notes
Record → `@sd/VNOTES/<id>.pcm` (streamed, never held in RAM) → chunked upload with CRC-32 accumulated on the fly → VACK.
Radio busy ⇒ the exact frame is held and retried. Link drop ⇒ restart from VSTART. No VACK in 10 s ⇒ one retry with the
**same id** (`OS_CFG_VOICE_RETRY_SAME_ID`), then *Failed* (kept, retriable after reboot).
**Mic seam:** `mic_es7210.cpp` is the ring-buffer/capture-task half; the ES7210 + I2S RX bring-up is three weak functions
(`os_mic_hw_init/read/deinit`) you bind to Waveshare's capture demo for this board. Until then the app says "Microphone /
SD card not available". Speaker (ES8311) and mic share I2S: create RX together with `AudioManager`'s TX channel.

## Voice unlock (ESP-SR)
Order: gesture -> PIN -> "Say: Hi ESP" -> open. With voice ON the watch is marked unlocked only after the voice step or the
recovery code. `OsUnlockChain` (`os_unlock.cpp`) holds the state; `shell_voice.cpp` holds the screens and settings.
Build with `OS_CFG_UNLOCK_VOICE=1`; the runtime must also set `OsBootCfg::voiceEngine` and `::speaker` (neither port is
included yet). Switching it on needs an enrolled voice, 3 passed tests and a recovery code. An unavailable engine or a
missing voiceprint requires the recovery code. PWR, screen off, lock and ringing alarms stop the mic and leave it locked.
Enrolment audio comes from `OsBootCfg::mic`. Voice is a convenience step, not a secret (see SECURITY.md).

## Not in this drop (on purpose)
ESP-SR integration · ES7210 register bring-up · BLE/OTA updater (never unauthenticated) · music app · image faces.
