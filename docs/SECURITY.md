# WatchOS — security model (what is enforced, what is not)

## Enforced in code (and tested)
* **Device PIN**: 6 digits, PBKDF2-HMAC-SHA256 ×20 000, 16-byte random salt, constant-time compare. No default PIN — first
  unlock runs a set-PIN flow. Separate from the vault PIN/key; neither unlocks the other.
* **Lockout**: failure counter is persisted **before** the comparison (pulling power mid-check can't dodge a count).
  5th failure → 30 s, then 1 min, 5 min, 15 min, 1 h (9–11), 24 h (≥12). Survives reboots (absolute UTC deadline; if the RTC
  is unusable the full penalty restarts). A clock set backwards never extends it beyond the penalty. **A clock set forwards
  does shorten it** — see "NOT enforced" item 8.
* **Damaged PIN record fails closed**: if the record file exists but cannot be read or parsed, the watch reports
  "Storage error", refuses every PIN and never offers to set a new one. Recovery needs the flash storage erased over USB.
  A *missing* file is still treated as first run (including a LittleFS that failed to mount).
* **Scrambled keypad** (all ten digits shuffled per open), auto-submit at 6 digits, PIN buffers zeroed.
* **Companion link**: with `OS_CFG_LINK_REQUIRE_ENC=1` (default) every writable characteristic and INFO require an
  *encrypted* link and the transport **refuses to notify** (task titles, ops, voice audio) until the link is encrypted.
  Bonding/pairing reuse your existing LE-SC flow and pairing UI. `OS_CFG_LINK_REQUIRE_MITM=1` demands authenticated pairing.
* **Validate-before-commit**: a snapshot/widget stream is committed only if frames are in order, counts match, length matches
  and CRC-32 matches, and the JSON passes schema checks; otherwise ACK ok=0 and the previous data stays. Fuzzed in tests.
* **Face packs** are declarative data with strict bounds — no scripts, no image decoders on untrusted files.
* **Locked screen** shows task *counts* only, never titles (`OS_CFG_FACE_TASKS_WHEN_LOCKED`). Weather older than 3 h is
  shown as unavailable, never as current.

## NOT enforced — be clear-eyed
1. **Gesture and voice are not factors.** A swipe isn't a secret and ESP-SR WakeNet is speaker-independent. Device security
   = the PIN. `OS_CFG_VOICE_REQUIRED` exists but only changes UX.
2. **Offline attacks need flash encryption.** With physical access, esptool can read flash: the PIN record, lockout counter
   and your LittleFS data are then readable/rewritable, and a 6-digit PIN falls to offline brute force despite PBKDF2.
   Real protection = **Flash Encryption + Secure Boot v2 + NVS encryption**. These are **irreversible eFuse** operations
   and are deliberately NOT enabled by this drop — decide before you ship units. Recipe: enable in `sdkconfig`
   (`CONFIG_SECURE_FLASH_ENC_ENABLED`, `CONFIG_SECURE_BOOT_V2_ENABLED`, "Release" mode, and
   `CONFIG_SECURE_UART_ROM_DL_MODE`), test in *Development* mode first (limited re-flashes), keep the signing key offline.
   Hardware-backed PIN KDF (eFuse HMAC key) is the next step and not implemented.
3. **No OTA transport is shipped.** If you add one it must verify a signature (Secure Boot v2 / app signing) *and* require a
   bonded link — an unauthenticated BLE updater on a password device is remote code execution.
4. **Just-Works pairing** gives encryption but no MITM protection at pairing time (and your `BleKeyboardManager` auto-confirms
   the numeric-comparison on the watch side, so the comparison happens only on the other device). Pair in a trusted place;
   use `OS_CFG_LINK_REQUIRE_MITM=1` if your board can confirm a passkey.
5. **No memory isolation between apps** (one address space). Keys never leave VaultCore, and the vault is locked on every exit.
6. The advertised name `VentunoWatch` is static (the board scans for it). That is a trackable identifier; pick a bland
   name + private address if that matters (`OS_CFG_BLE_NAME`, then update the board).
7. **Voice-note PCM on the SD card is unencrypted** until the board ACKs (then deleted).
8. **USB can set the clock while the watch is locked** (`T<epoch>` in `main.cpp`). Setting it forwards and rebooting skips
   a pending PIN lockout; the failure counter is kept, so each skip buys one guess. Fix: ignore `T` while locked.
9. **The companion link stays up while the watch is locked** (`OS_CFG_LINK_ONLY_WHEN_UNLOCKED=0`), which differs from the
   roadmap §3bis default. A bonded board can push data and receive queued ops at any time.
10. **Secret zeroing is partial.** PIN buffers and the PIN record copies are wiped; the SHA-256 working state inside
    `os_pbkdf2_sha256` (`os_util.cpp`) is not.

## Corrections to my earlier review (from reading your tree)
* Flash is **32 MB** (Waveshare ESP32-S3-Touch-AMOLED-2.06). Your v6.7 config had deliberately kept the image header at 16 MB; WatchOS switches
  `platformio.ini`, `sdkconfig.defaults`, `sdkconfig.waveshare-amoled-206` to 32 MB and `partitions_os.csv` uses the whole chip.
* **RTC INT is GPIO 39, which is not an RTC-capable pin on the S3**, so a PCF85063 alarm cannot wake the chip from deep
  sleep. Alarms work while the CPU runs (screen dark/AOD/light-sleep wake via GPIO is fine); they do **not** ring while the
  watch is powered off or in the PWR-key deep sleep. (IMU INT1 = GPIO21 *is* RTC-capable if you want tap-to-wake.)
* Your hardware has a **haptic motor** (`haptic_manager`) — reminders use it; no "silent reminders" gap.
