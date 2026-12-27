# SecureVault firmware v6.7 → **WatchOS 7.0**

> **Base tree:** this is built on your *full* `firmware_portrait_ux_v6_7.zip` (all legacy UI sources, `Adafruit GFX`, `-DUX_NEW_UI=1`,
> `env:waveshare-amoled-206` intact). An earlier drop of mine was based on the stripped "clean" copy and could not compile — fixed here.
> `python3 tools/check_tree.py` verifies the tree (every `#include` resolves, `lib_deps` cover every third-party header, legacy UI present);
> it reports 12 problems on the old clean copy and 0 on this tree. **Only 11 of your files are modified** — see `patches/watchos_core_changes.patch`
> (generated against your full upload); everything else is new files under `src/os`, `src/services`, `src/apps`, `include/os`.

Your tested v6.7 firmware, extended with a kernel, shell and apps. The vault UI is hosted unchanged as the **Vault** app.
**Faces (designed in Figma, see `docs/FACES.md`):** Classic Analog · Modular · Rings — numerals/ticks/hands, icon complications with notification badges,
timer chip, next-task row, notification strip, activity rings; tap a complication to open its app (locked watch asks for the PIN first).
Apps: Vault · Tasks (+Alarms) · Voice notes · Clock (stopwatch/timer) · 2048 · Setup.

```
pio run -e watchos            # new env (extends env:ux, adds -DOS_ENABLED=1 + partitions_os.csv)
pio run -e ux                 # the old vault-only build still works exactly as before
```
**First flash must be a full flash** (`pio run -e watchos -t erase`, then upload): the partition table changed
(A/B slots + ESP-SR model partition) so LittleFS moves and device settings reset. The vault on the SD card is untouched.
Copy `sdcard_template/FACES/` to the SD card root to get two sample watch faces.

First boot: swipe up on the face → *New PIN* (6 digits, twice) → launcher.

## What was verified, and how (be sceptical of anything not on this list)
| Check | Result |
|---|---|
| Logic tests on host (`test_logic`, 1111 checks; `test_apps`, 95 incl. face-pack validator, every shipped face, complication data + lock-screen privacy) incl. crypto vectors, frame rejection, alarm no-re-ring, PIN lockout across reboots, voice upload over a congested radio | pass; deliberately breaking the alarm and PIN code makes them fail |
| Real shell + 6 apps + 3 Figma faces on LVGL 9.2.2 host (`os_harness`, 72 checks: complication taps, dashboard is Vault-only, selected-tab contrast on white/black accents, second hand sweeps continuously, 35 screenshots in `docs/screenshots`) | pass; 150 app launches leak 0 bytes |
| Your original `ux_harness` on the rebased tree | 43/43 (identical to your untouched upload) |
| Patch applies cleanly to your FULL v6.7 upload, and reverses cleanly | yes (`patches/watchos_core_changes.patch`) |
| `tools/check_tree.py` (include closure + lib_deps + legacy UI present) | OK |
| Device-only files (`os_port_device`, `ventuno_ble`, `mic_es7210`) | **syntax-checked against stub headers only** |

## NOT verified / not included — you must do these
1. **Never built with ESP-IDF/PlatformIO and never run on the watch** (the PlatformIO/Espressif toolchains cannot be downloaded in my sandbox, so the final `pio run` is yours; everything else above was checked without it). Expect a compile round for the device glue
   (NimBLE-Arduino 2.x property names/`NimBLEAttValue`, stack sizes, the weak-hook pattern in `ble_keyboard_manager.cpp`).
2. **Ventuno frame header layouts are placeholders** — your demo protocol docs weren't uploaded. Reconcile
   `docs/VENTUNO_LINK.md` ↔ `include/os/ventuno_proto.h` + `src/services/ventuno_frames.cpp` (the only two files that know them).
   The board must also **pair/bond** with the watch once (links are encrypted-only by default); see `docs/SECURITY.md`.
3. **Microphone:** the ES7210/I2S capture is a 3-function seam (`os_mic_hw_*`) to bind to Waveshare's demo; until then Voice notes shows "not available".
4. **ESP-SR voice unlock** is interface-only (`OS_CFG_UNLOCK_VOICE=0`).
5. **Flash encryption / secure boot** are *not* enabled (irreversible) — read `docs/SECURITY.md` before shipping units.
6. No icon glyph for microphone/play/gamepad exists in your icon font (apps reuse NOTE/STAR/CLOCK); add glyphs when you next regenerate it.
7. Alarms don't ring while powered off / deep-asleep (RTC INT is GPIO 39, not an RTC pin on the S3).

Docs: `docs/OS_ARCHITECTURE.md` · `docs/SECURITY.md` · `docs/VENTUNO_LINK.md` · `tools/os_harness/README.md`
