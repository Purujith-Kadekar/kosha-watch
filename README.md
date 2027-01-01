<a id="top"></a>

<div align="center">

<img src="docs/media/banner.png" alt="Kosha: five screens of the watch, with the analog face in front" width="100%">

# Kosha

**A private, offline-first watch OS with an encrypted password vault inside it.**<br>
*Kosha* (कोश) is Sanskrit for a treasury, or a sheath that keeps something safe.

![Board](https://img.shields.io/badge/Board-ESP32--S3--Touch--AMOLED--2.06-E7352C?style=for-the-badge&logo=espressif&logoColor=white&labelColor=161B22)
![UI](https://img.shields.io/badge/UI-LVGL%209.2.2-389EFF?style=for-the-badge&labelColor=161B22)
![SDK](https://img.shields.io/badge/ESP--IDF-5.5-F5A623?style=for-the-badge&labelColor=161B22)
![Build](https://img.shields.io/badge/Build-PlatformIO-FF7F00?style=for-the-badge&logo=platformio&logoColor=white&labelColor=161B22)
![Vault](https://img.shields.io/badge/Vault-AES--256--GCM-2EC466?style=for-the-badge&labelColor=161B22)
![Cloud](https://img.shields.io/badge/Cloud-none-9673FF?style=for-the-badge&labelColor=161B22)

Developed by **Purujith Kadekar**

<img src="docs/media/demo-unlock.gif" alt="Unlocking the watch, opening the vault and revealing a password" width="300">
&nbsp;&nbsp;&nbsp;&nbsp;
<img src="docs/media/demo-aod.gif" alt="The analog face fading into the always-on display and back" width="300">

</div>

> [!WARNING]
> Kosha keeps passwords, and it is a personal project. It has had no independent security audit, and flash encryption and Secure Boot are **not** switched on. Read [Security](#security) before you store anything you cannot afford to lose.

> [!IMPORTANT]
> The battery and Bluetooth changes in **v7.5** pass a PC build and PC tests, but have **not been tried on a watch yet**. See the [changelog](CHANGELOG.md).

> [!NOTE]
> Every screen in this file was drawn by the firmware's own UI code, running in the PC test harness with made-up sample data. The watch case around each screen is a drawing, not a photo.

---

## Contents

<table>
<tr><th>Build</th><th>Use</th><th>Understand</th></tr>
<tr valign="top">
<td>

1. [What you will build](#what-you-will-build)
2. [What it can do](#what-it-can-do)
3. [Hardware, part by part](#hardware-part-by-part)
4. [Pin map](#pin-map)
5. [Battery](#battery)
6. [Build and flash](#build-and-flash)
7. [Prepare the SD card](#prepare-the-sd-card)
8. [First start](#first-start)
9. [Test checklist](#test-checklist)

</td>
<td>

10. [Buttons and gestures](#buttons-and-gestures)
11. [Watch faces and widgets](#watch-faces-and-widgets)
12. [The vault](#the-vault)
13. [Tasks and reminders](#tasks-and-reminders)
14. [Voice notes](#voice-notes)
15. [Clock, music and 2048](#clock-music-and-2048)
16. [Settings](#settings)
17. [Connecting to other devices](#connecting-to-other-devices)

</td>
<td>

18. [Security](#security)
19. [How it works](#how-it-works)
20. [Project layout](#project-layout)
21. [Testing without a watch](#testing-without-a-watch)
22. [Fix a problem](#fix-a-problem)
23. [Safety](#safety)
24. [Questions](#questions)
25. [Words used here](#words-used-here)
26. [All documents](#all-documents)
27. [Future work](#future-work)
28. [Licence and credits](#licence-and-credits)

</td>
</tr>
</table>

---

## What you will build

A wrist device that tells the time, holds your logins and types them into your computer over Bluetooth, and keeps your tasks, reminders and voice notes. It needs no account, no internet connection and no server.

<table>
<tr>
<td width="50%" align="center"><img src="docs/media/gallery-unlock.png" alt="Choosing a PIN, unlocking, a wrong PIN and the app launcher"><br><b>A locked watch that opens only with your PIN</b></td>
<td width="50%" align="center"><img src="docs/media/gallery-widgets.png" alt="Weather, stopwatch, tasks and reminders widgets"><br><b>Glance pages one swipe from the face</b></td>
</tr>
<tr>
<td width="50%" align="center"><img src="docs/media/gallery-connect.png" alt="Bluetooth pairing, AP mode, Wi-Fi QR code and USB dashboard"><br><b>Local links you can see and control</b></td>
<td width="50%" align="center"><img src="docs/media/gallery-clock-games.png" alt="Stopwatch, timer, quick timer and 2048"><br><b>Everyday tools, and a game</b></td>
</tr>
</table>

<p align="right"><a href="#top">Back to contents ↑</a></p>

## What it can do

| Area | Features |
|---|---|
| **Vault** | Logins, cards, identities, notes and passkeys, with one-time codes (TOTP) on logins. Search, filters, favourites. Types into a computer or phone as a Bluetooth keyboard. |
| **Watch** | Three built-in faces, your own faces from the SD card, always-on display, raise to wake, four glance pages. |
| **Planner** | Tasks and reminders, added on the watch or synced from a VENTUNO Q board. Vibrating alerts. |
| **Voice** | Records voice notes as MP3 and sends them to the board. Optional "Hi ESP" step at unlock. |
| **Tools** | Stopwatch with laps, countdown timer, MP3 player, 2048. |
| **Privacy** | Two separate PINs, scrambled keypads, growing lockouts, no task or note text on the locked face. |
| **Offline** | Wi-Fi stays off unless you start AP mode. Nothing is sent to a cloud. |

<p align="right"><a href="#top">Back to contents ↑</a></p>

---

## Hardware, part by part

The whole watch is one ready-made board: the **[Waveshare ESP32-S3-Touch-AMOLED-2.06](https://www.waveshare.com/wiki/ESP32-S3-Touch-AMOLED-2.06)**. Add a battery, a microSD card and a case, and there is nothing to solder to the GPIOs.

<img src="docs/media/diagram-hardware.png" alt="Block diagram of the board: the ESP32-S3 and every chip connected to it" width="100%">

### Parts to get

| Part | Needed? | Notes |
|---|---|---|
| Waveshare ESP32-S3-Touch-AMOLED-2.06 | Yes | [Wiki](https://www.waveshare.com/wiki/ESP32-S3-Touch-AMOLED-2.06) and [vendor examples](https://github.com/waveshareteam/ESP32-S3-Touch-AMOLED-2.06) |
| LiPo cell, 3.7 V, size 603030, with protection circuit | Yes | Read [Battery](#battery) first |
| microSD card | Yes, for the vault | Two partitions, see [Prepare the SD card](#prepare-the-sd-card) |
| USB-C data cable | Yes | A charge-only cable cannot flash |
| VENTUNO Q board | Optional | Syncs tasks, reminders and weather; receives voice notes |

### Every component and what Kosha does with it

<details open>
<summary><b>ESP32-S3R8: the brain</b></summary>

A dual-core microcontroller running up to 240 MHz, with 8 MB of PSRAM, 32 MB of flash, Wi-Fi, Bluetooth LE and native USB. PSRAM holds the screen buffers, the music buffer and other large data. While the screen is dark and USB is unplugged, the chip light-sleeps between loop passes.
</details>

<details>
<summary><b>CO5300 AMOLED: the screen (2.06 inch, 410 × 502)</b></summary>

Driven over four-wire QSPI. AMOLED pixels that are black are off, so the dark themes and the always-on clock save power. In v7.5 the display's enable rail is also switched off while the panel sleeps.
</details>

<details>
<summary><b>FT3168: touch</b></summary>

A capacitive touch controller on I2C (`0x38`). Every tap, swipe and scroll comes from here. The touch that wakes the screen is swallowed, so it cannot press a key by accident.
</details>

<details>
<summary><b>AXP2101: power management</b></summary>

Charges the cell (4.20 V target, 300 mA, 25 mA termination), reports voltage and percentage, reads the PWR key and switches supply rails. "Power off" cuts the rails through this chip; it is not just deep sleep.
</details>

<details>
<summary><b>QMI8658: motion sensor</b></summary>

A six-axis accelerometer and gyroscope. Kosha uses it for raise-to-wake.
</details>

<details>
<summary><b>PCF85063: real-time clock</b></summary>

Keeps time in UTC. One-time codes need UTC, and everything you read on screen is converted to your time zone (UTC+5:30 by default). Its alarm line cannot wake the chip from deep sleep, so reminders do not ring while the watch is powered off.
</details>

<details>
<summary><b>ES8311 codec and NS4150B amplifier: sound</b></summary>

The codec turns digital audio into a signal and the amplifier drives the speaker. Both are powered down when nothing is playing.
</details>

<details>
<summary><b>ES7210: microphone converter</b></summary>

Brings microphone audio in over I2S for voice notes and for the "Hi ESP" wake word.
</details>

<details>
<summary><b>Vibration motor (GPIO 18)</b></summary>

Short patterns for taps, back, success, error and lock. Timers and reminders vibrate without sound.
</details>

<details>
<summary><b>microSD slot</b></summary>

On its own SPI bus. The first partition holds the encrypted vault; the second holds music and voice notes.
</details>

<details>
<summary><b>BOOT and PWR buttons, USB-C</b></summary>

See [Buttons and gestures](#buttons-and-gestures). USB-C charges, flashes, prints the serial log and carries Dashboard mode.
</details>

<p align="right"><a href="#top">Back to contents ↑</a></p>

## Pin map

<details>
<summary><b>GPIO assignments</b> (from <a href="include/board_config.h">board_config.h</a> and <a href="docs/GPIO_MAP.md">GPIO_MAP.md</a>)</summary>

| GPIO | Signal | Used for |
|---|---|---|
| 0 | BOOT | Button (hold during reset for download mode) |
| 1, 2, 3, 17 | SD MOSI, SCK, MISO, CS | microSD |
| 4, 5, 6, 7 | QSPI D0-D3 | Display data |
| 8 | LCD_RESET | Display reset |
| 9 | TP_RESET | Touch reset |
| 10 | PWR key | Button, through the AXP2101 |
| 11, 12 | QSPI clock, chip select | Display |
| 13 | TE | Tearing signal (unused) |
| 14, 15 | I2C SCL, SDA | Shared sensor bus |
| 16, 41, 45 | I2S MCLK, BCLK, LRCK | Audio clocks |
| 18 | Motor | Vibration |
| 19, 20 | USB D-, D+ | Native USB |
| 21 | IMU INT1 | Motion interrupt (unused) |
| 38 | TP_INT | Touch interrupt |
| 39 | RTC_INT | Clock interrupt (unused) |
| 40, 42 | I2S data out, in | To the codec, from the mic converter |
| 46 | PA_CTRL | Amplifier enable |

</details>

| I2C address | Chip |
|---|---|
| `0x18` | ES8311 audio codec |
| `0x34` | AXP2101 power |
| `0x38` | FT3168 touch |
| `0x40` | ES7210 microphone converter |
| `0x51` | PCF85063 clock |
| `0x6B` | QMI8658 motion |

<p align="right"><a href="#top">Back to contents ↑</a></p>

---

## Battery

<img src="docs/media/diagram-power.png" alt="Screen and power states: active, dim, dark, re-locked, powered off" width="100%">

> [!CAUTION]
> The firmware charges at **300 mA**, chosen for a 603030 cell of about 500 mAh. **Do not charge a smaller cell, including the old stock cell, with this setting.** For a cell of about 300 mAh, set `PMU_CHARGE_CURRENT_CODE` to `4` (100 mA) in `include/board_config.h` and flash again.

Before you fit a new cell:

- Check the **polarity** of its connector against the board with a multimeter. Cells that fit the same socket are not always wired the same way.
- Check that it **fits**. A 603030 cell is 30 mm wide, which is wider than a 602030.
- Use a cell with a built-in protection circuit, and never a swollen or damaged one.

| Setting | Value |
|---|---|
| Charge target | 4.20 V |
| Charge current | 300 mA |
| Low-battery warning | 10 % |
| Clean power-off | 3.40 V or lower for 30 s, on battery |
| Hardware cut-off (AXP2101) | 3.10 V |
| Screen timeout choices | 5, 10, 15 or 30 s |
| Always-on display | Off by default |
| Bluetooth switched off | The BLE stack stops after 15 s |

**Run time has not been measured on v7.5**, so no figure is promised here. To get the most from a charge: leave always-on off, keep brightness moderate, use a short timeout, switch Bluetooth off when you do not need it, and go easy on the speaker.

<p align="right"><a href="#top">Back to contents ↑</a></p>

---

## Build and flash

### 1. Install the tools

Install [PlatformIO Core](https://docs.platformio.org/en/latest/core/installation/index.html), or the PlatformIO extension for VS Code. The first build downloads the ESP-IDF toolchain and libraries, so it needs internet and some time.

### 2. Build and upload

```bash
cd watchos
pio run -e watchos                  # build only
pio run -e watchos -t upload        # build and flash
pio run -e watchos -t flashmodel    # "Hi ESP" wake word, once per board
pio device monitor -e watchos       # serial log
```

> [!IMPORTANT]
> Always pass **`-e watchos`**. The other environments build different firmware.

> [!WARNING]
> If the watch had an older partition layout, erase it once first with `pio run -e watchos -t erase`. This wipes settings, the device PIN and Bluetooth pairings. The vault is on the SD card and is not touched, but copy it to your computer anyway.

If the board is not found, hold **BOOT** while you plug in USB, then upload again.

<details>
<summary><b>All build environments</b></summary>

| Environment | What it builds |
|---|---|
| `watchos` | **The watch OS. Use this one.** |
| `watchos-voicediag` | Adds the `MICTEST` and `WAKETEST` serial commands |
| `ux` | The vault alone, with the LVGL interface |
| `ux-test` | `ux` with test commands that accept a PIN over USB. Never use it on a daily watch. |
| `waveshare-amoled-206` | The original vault interface, kept as a fallback |

</details>

<details>
<summary><b>Flash layout</b></summary>

<img src="docs/media/diagram-flash.png" alt="How the 32 MB of flash is divided" width="100%">

The two app slots prepare for signed over-the-air updates, but no update transport is included: flash over USB.
</details>

## Prepare the SD card

1. Make **two partitions** on the card.
2. The **first** partition holds the vault (`vault.db`). Watch faces from `sdcard_template/` go here too.
3. Format the **second** partition as **FAT32 or FAT16**. It holds your MP3 music and voice notes.
4. To try the sample faces, copy `sdcard_template/FACES/` to the card, then pick **Neon** or **Terminal** in *Settings → Watch face*.

## First start

1. Flash the watch and set the clock. It syncs from the serial line (`T<unix-epoch>`), or use `tools/rtc_setter/`.
2. Swipe up on the watch face and **choose a 6-digit device PIN**. There is no default, and you should write it somewhere safe.
3. Open **Vault**. A fresh vault's PIN is **`1234`**.

> [!CAUTION]
> Change the vault PIN from `1234` straight away: open the Vault, go to its settings, then **Change PIN** (4 to 8 digits). The vault is encrypted again with the new PIN.

4. Open *Settings* to pick a face, theme, time zone and screen timeout.
5. Pair your computer over Bluetooth to type logins into it.

## Test checklist

Run through this on the real watch after flashing.

- [ ] The watch boots without a reset loop
- [ ] The device PIN unlocks it, and a wrong PIN is rejected
- [ ] The screen dims, goes dark and wakes by touch, BOOT, PWR and wrist raise
- [ ] PWR short press locks; a 5 s hold powers off
- [ ] Bluetooth pairs after you tap **Pair**, and a login types correctly
- [ ] Typing still works while the watch is charging
- [ ] The Bluetooth tile switches off and on without hanging
- [ ] The screen is not black after sleeping (if it is, see [Fix a problem](#fix-a-problem))
- [ ] A changed vault entry survives a restart
- [ ] A voice note records and reaches the board
- [ ] A reminder vibrates

<p align="right"><a href="#top">Back to contents ↑</a></p>

---

## Buttons and gestures

| Action | Where | Result |
|---|---|---|
| Touch, BOOT, PWR or wrist raise | Screen dark | Wake |
| **PWR**, short press | Anywhere | Lock and screen off (silences a ringing alert) |
| **PWR**, hold 5 s | Anywhere | Power off. Press PWR to start again. |
| **BOOT**, press twice | Watch face | Open the PIN pad |
| Swipe up | Watch face | Unlock |
| Swipe up from the bottom edge | In an app | Home |
| Swipe left | Watch face | Glance pages |
| Swipe in from the left edge | In an app | Back |
| Swipe in from the right edge | In the vault | Forward to the page you just left |
| Swipe down from the top | Unlocked | Control centre (vault items appear only inside Vault) |

## Watch faces and widgets

<img src="docs/media/gallery-faces.png" alt="Classic analog, modular, rings, always-on, timer, reminder and two SD card faces" width="100%">

The three built-in faces and any SD card face use the same format: a single `face.json` that lists what to draw and where. A face can show the time, date, battery, link state, tasks, next reminder, weather, timers and rings. Packs are plain data with strict limits, so a face file cannot run code. While the watch is locked, faces show **counts only**, never the text of a task.

Check your own face on a PC with `tools/facepack`, and see [docs/FACES.md](docs/FACES.md) for every field.

<p align="right"><a href="#top">Back to contents ↑</a></p>

## The vault

<img src="docs/media/gallery-vault.png" alt="Vault lock, list, login detail, revealed password, one-time code, entry types, search and lockout" width="100%">

- **Five kinds of entry:** login, card, identity, note and passkey.
- **Type, don't read:** one tap sends a username, a password or the whole login to the paired computer. The vault must be unlocked.
- **Hidden by default:** tap a hidden value to show it; it hides again by itself.
- **One-time codes** with a countdown ring, calculated on the watch.
- **Passkeys:** the watch creates and signs P-256 passkeys for a companion program over encrypted Bluetooth, only while unlocked.
- **Storage:** up to 256 entries in `vault.db` on the SD card, encrypted with AES-256-GCM using a key derived from the vault PIN with PBKDF2.

<img src="docs/media/gallery-vault-settings.png" alt="Themes, sunlight theme, change PIN and factory reset" width="100%">

## Tasks and reminders

<img src="docs/media/gallery-tasks.png" alt="Task list, on-screen keyboard, time wheel and ringing reminder" width="100%">

Add, tick and delete tasks and reminders on the watch, with a full keyboard and a scroll-wheel time picker. With a VENTUNO Q board connected they sync both ways, and changes made while out of range wait in a queue. A reminder rings once; if the watch was busy it still rings up to 15 minutes late, and after that it is marked as missed.

## Voice notes

<img src="docs/media/gallery-voice.png" alt="Voice notes screen, recording, sent, and a new task made from a note" width="100%">

Record up to 60 seconds. Notes are saved as MP3 on the second SD partition and sent to the board over Bluetooth, which can turn a note into a task. A failed transfer is kept and can be sent again.

## Clock, music and 2048

The stopwatch and timer keep running after you leave the app.

<img src="docs/media/gallery-music.png" alt="Music folders, now playing, mini player and control centre transport" width="100%">

The music player plays **MP3 files** from folders on the second SD partition, through the watch speaker, with shuffle and repeat. It has no album art, playlists or Bluetooth audio, and titles in non-Latin scripts show as boxes. The speaker uses a lot of battery.

## Settings

<img src="docs/media/gallery-settings.png" alt="Settings list, screen settings, companion link and control centre" width="100%">

| Page | What you can change |
|---|---|
| Device PIN | Change the unlock PIN |
| Auto-lock | Immediately, 30 s, 2, 5 or 15 minutes after the screen goes dark |
| Display | Brightness, timeout, always-on, Flip to wake (raise your wrist), vibration |
| Theme and clock | Theme, 12 or 24 hour, time zone |
| Watch face | Built-in faces and SD card packs |
| Companion link | Status, sync now, forget paired devices |
| About | Version and diagnostics |
| Voice unlock | Enrol, test, recovery code |

### Voice unlock (optional)

<img src="docs/media/gallery-voiceunlock.png" alt="Voice unlock setup, listening, rejected and recovery code" width="100%">

> [!WARNING]
> This checks the **words only, not who says them**. Anyone who knows your PIN and says "Hi ESP" gets in. Treat it as a gesture, not a second factor. It has not been confirmed working on the watch.

Flash the model with `flashmodel`, set a 10-digit recovery code, pass the practice test three times, then switch it on.

<p align="right"><a href="#top">Back to contents ↑</a></p>

---

## Connecting to other devices

<img src="docs/media/diagram-link.png" alt="The four local connections: VENTUNO Q, Bluetooth keyboard, AP mode and USB dashboard" width="100%">

### Type logins over Bluetooth

1. Turn Bluetooth on in the control centre.
2. On your computer or phone, add a new Bluetooth device.
3. Compare the code on both screens and tap **Pair** on the watch. Nothing pairs without that tap.
4. Click into a text box, then tap **Type login** on the watch.

### AP mode: edit the vault from a browser

From the Vault's control centre, start AP mode. The watch makes its own Wi-Fi hotspot with a **new password and code every time**. Scan the QR code to join, then open `http://192.168.4.1/`. It turns itself off after 5 minutes without use. Details: [docs/AP_MODE.md](docs/AP_MODE.md).

### Dashboard mode: over USB

Plug into your PC, start Dashboard mode and type the code from the watch into the desktop app. The desktop app is not part of this repository.

### VENTUNO Q companion

The board connects to the watch (advertised as `VentunoWatch`) over encrypted Bluetooth and sends tasks, reminders and weather. Protocol: [docs/VENTUNO_LINK.md](docs/VENTUNO_LINK.md).

<p align="right"><a href="#top">Back to contents ↑</a></p>

---

## Security

<img src="docs/media/diagram-unlock.png" alt="The two PIN locks, key derivation and the lockout schedule" width="100%">

### What is enforced

- A **6-digit device PIN**, stored as a salted PBKDF2-HMAC-SHA256 hash (20,000 rounds), with no default.
- A **separate vault PIN** and key. Neither PIN unlocks the other.
- **Scrambled keypads**, so fingerprints and onlookers learn less.
- The **failure counter is saved before the PIN is checked**, so cutting power does not dodge it.
- A damaged PIN record **fails closed**.
- The companion link accepts **encrypted** connections only, and pairing needs your tap.
- Incoming data is checked for order, length, CRC and format before it replaces anything.

### What is NOT protected

> [!CAUTION]
> Someone who takes the watch apart, with time and tools, is outside what this firmware defends against.

| Gap | What it means |
|---|---|
| No flash encryption or Secure Boot | Flash can be read over USB, and a 6-digit PIN can then be brute-forced offline |
| USB can set the clock while locked | Moving the clock forward can shorten a lockout |
| Voice step ignores the speaker | The PIN is the only real factor |
| No memory isolation between apps | All code shares one address space |
| Companion link stays up while locked | A bonded board can still push and receive data |
| Fixed Bluetooth name | The watch can be recognised and tracked by it |
| Task, reminder and song titles | Some can be seen on the watch without unlocking |
| Partial memory wiping | Not every intermediate value is zeroed |

Flash Encryption and Secure Boot v2 burn **irreversible** eFuses, which is why they are left to you. The full list is in [docs/SECURITY.md](docs/SECURITY.md).

<p align="right"><a href="#top">Back to contents ↑</a></p>

---

## How it works

<img src="docs/media/diagram-software.png" alt="Software layers: apps, shell, kernel, services and core firmware" width="100%">

| Layer | Job |
|---|---|
| **Apps** | One class each, registered in `src/apps/apps_all.cpp`. One runs in front at a time, and its timers and event subscriptions are released when it closes. |
| **Shell** | Watch faces, launcher, PIN pad, banners, alarm screen, always-on. |
| **Kernel** | App host, event bus, atomic file storage, time, security and screen power states. |
| **Services** | Bluetooth link, task mirror, voice notes, music and widgets, which keep working with no app open. |
| **Core firmware** | The vault, Bluetooth keyboard, Dashboard and AP modes, the LVGL port and the chip drivers. |

<details>
<summary><b>What happens at boot</b></summary>

1. The theme loads, and storage is mounted (`/littlefs` for settings, `/sd` for the card).
2. The clock chip becomes the time source.
3. The device PIN record and the list of alarms already rung are loaded.
4. The companion link restores the last good tasks and widgets and queues unsent changes.
5. Interrupted voice-note uploads resume.
6. Apps register, and the locked watch face appears.

</details>

<details>
<summary><b>Add your own app</b></summary>

1. Write `class MyApp : public WatchApp` with `info()` and `create(AppCtx&)`.
2. Use `ctx.timer()` and `ctx.subscribe()` so they are released automatically.
3. Add one line to `src/apps/apps_all.cpp`.

See [docs/OS_ARCHITECTURE.md](docs/OS_ARCHITECTURE.md).
</details>

## Project layout

```text
watchos/
├── src/
│   ├── apps/          the seven apps
│   ├── os/            kernel and shell
│   ├── services/      Bluetooth link, voice notes, music, widgets
│   ├── ux_*.cpp       LVGL screens and widgets
│   └── *.cpp          vault, Bluetooth, web portal, drivers
├── include/           headers; board_config.h holds pins and power settings
├── assets/faces/      the built-in faces as JSON
├── sdcard_template/   sample faces for the SD card
├── components/        vendored ESP-IDF components
├── third_party/       vendored libraries
├── models/            wake-word model
├── tools/             PC test harnesses and helper scripts
├── docs/              design notes and the images in this file
└── platformio.ini     build environments
```

## Testing without a watch

The real interface runs on a PC against stand-in hardware, with simulated touches. This needs the LVGL 9.2.2 source.

```bash
tools/os_harness/run_all.sh /path/to/lvgl-9.2.2
```

It covers the shell and apps, PIN and lockout logic, the companion protocol, alarms, music and a memory-leak soak, and writes screenshots. `tools/ux_harness` checks the vault screens. **These prove logic and layout, not battery life, radio, audio or sensors**: only the watch can do that.

<p align="right"><a href="#top">Back to contents ↑</a></p>

---

## Fix a problem

| Problem | What to try |
|---|---|
| Upload fails or no port | Use a data cable. Hold BOOT while plugging in. Close any serial monitor. |
| Screen stays black after sleep | Set `PMU_GATE_DISPLAY_RAIL` to `0` in `board_config.h` and flash again |
| Boot loop after an update | Erase once (`-t erase`), then upload |
| Vault will not open or save | Check the card and its first partition. Back up `vault.db`. |
| Music says "No card" | The second partition must be FAT32 or FAT16 and hold `.mp3` files |
| Bluetooth will not connect | *Settings → Companion link → Forget paired devices*, remove the watch on the computer, pair again |
| Wrong time or rejected one-time codes | Set the clock again; check the time zone |
| Battery percentage looks wrong | Charge fully once, then check the `[PMU]` lines in the serial log |
| Wrist raise does nothing | Check *Settings → Display → Flip to wake*; build with `-DOS_MOTION_LOG=1` to see sensor values |
| "Voice engine error" | Flash the model, then try `watchos-voicediag` with `MICTEST` and `WAKETEST` |
| "Storage error" at the PIN pad | The PIN record is damaged. Recovery needs a flash erase. |

## Safety

- LiPo cells can catch fire if shorted, punctured, crushed or charged wrongly. Do not charge one unattended while you are still testing it.
- Insulate bare contacts inside the case and make sure nothing presses on the cell.
- Stop at once if the cell swells, smells or gets hot.
- Keep a backup of anything important that is in the vault.

## Questions

<details>
<summary><b>Does it need the internet?</b></summary>

No. Wi-Fi is used only as a local hotspot in AP mode.
</details>

<details>
<summary><b>Do I need the VENTUNO Q board?</b></summary>

No. The watch, vault and apps work alone. You lose weather, sync and voice-note delivery.
</details>

<details>
<summary><b>I forgot my device PIN. Can I get in?</b></summary>

Not on the watch. Erasing the flash resets the PIN, settings and pairings. The vault file still needs its own PIN.
</details>

<details>
<summary><b>I forgot my vault PIN.</b></summary>

The vault cannot be decrypted without it. A factory reset erases the vault so you can start again.
</details>

<details>
<summary><b>Will reminders ring when it is switched off?</b></summary>

No. They ring while the watch is running, including with the screen dark.
</details>

<details>
<summary><b>Is this a smartwatch replacement?</b></summary>

No. It has no phone notifications, app store or health tracking.
</details>

## Words used here

| Word | Meaning |
|---|---|
| **AES-256-GCM** | Encryption that also detects if the data was altered |
| **AMOLED** | A screen where each pixel makes its own light |
| **AOD** | Always-on display: a dim clock while the watch is idle |
| **BLE** | Bluetooth Low Energy |
| **BLE HID** | Bluetooth keyboard behaviour |
| **I2C, SPI, QSPI, I2S** | Wiring standards between chips |
| **LVGL** | The graphics library that draws the screens |
| **PBKDF2** | A deliberately slow way to turn a PIN into a key |
| **PMU** | The power-management chip |
| **PSRAM** | Extra working memory |
| **TOTP** | The 6-digit codes used for two-factor sign-in |

## All documents

| Document | About |
|---|---|
| [docs/OS_ARCHITECTURE.md](docs/OS_ARCHITECTURE.md) | Layers, threads, app lifecycle |
| [docs/SECURITY.md](docs/SECURITY.md) | Security model and its limits |
| [docs/VENTUNO_LINK.md](docs/VENTUNO_LINK.md) | Bluetooth protocol for the board |
| [docs/AP_MODE.md](docs/AP_MODE.md) | Hotspot and web portal |
| [docs/FACES.md](docs/FACES.md) | Watch face format |
| [docs/GPIO_MAP.md](docs/GPIO_MAP.md) | Full pin table |
| [CHANGELOG.md](CHANGELOG.md) | Release history |

Some documents were written for earlier versions. Where they differ from the code, the code is right.

## Future work

- Measure current on the watch and tune run time
- Speaker recognition for voice unlock
- Flash encryption, Secure Boot and hardware-backed key derivation
- Signed over-the-air updates
- Lock the serial clock command while the watch is locked

## Licence and credits

This repository does not yet include a licence for the project's own code. Code under `components/`, `third_party/` and `models/` belongs to its authors and keeps its own licence. Note before sharing firmware: music playback uses the **Helix MP3 decoder** (RealNetworks RPSL/RCSL) and voice notes use the **Shine** encoder (LGPL v2).

Built with [LVGL](https://lvgl.io), [NimBLE-Arduino](https://github.com/h2zero/NimBLE-Arduino), [Arduino-ESP32](https://github.com/espressif/arduino-esp32), [ESP-IDF](https://github.com/espressif/esp-idf), [ESP-SR](https://github.com/espressif/esp-sr), [ArduinoJson](https://arduinojson.org), [ESPAsyncWebServer](https://github.com/ESP32Async/ESPAsyncWebServer), [QRCode](https://github.com/ricmoo/QRCode) and [Adafruit GFX](https://github.com/adafruit/Adafruit-GFX-Library). Hardware by [Waveshare](https://www.waveshare.com).

<div align="center">

**Kosha** · made by Purujith Kadekar

<a href="#top">Back to contents ↑</a>

</div>
