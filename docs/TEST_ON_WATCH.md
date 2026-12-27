# Test on the watch (merged 7.1)

Nothing in this build has run on hardware. Copy `vault.db` off the SD card first.
Flash with `pio run -e watchos -t upload` (keeps settings), then keep `pio device monitor` open.

1. Boot: no reset loop, device PIN unlocks.
2. BLE: the watch shows up in a phone BLE scanner. Pair the board again (remove old bonds).
3. Sleep: timeout -> dim -> analog always-on face -> touch, BOOT, PWR and wrist raise each wake it.
   The first tap after waking must not be lost.
4. PWR: short press locks and sleeps; silences a ringing alarm; 5 s hold powers off.
5. Flip wake axes: if raising the wrist does nothing, build with `-DOS_MOTION_LOG=1` and send the log.
6. Vault: device PIN -> Vault -> vault PIN -> gear button -> Dashboard. Control centre must show no vault items.
7. Desktop app: change one password 20 times; every save succeeds; reboot and check it stayed.
8. Voice note: record, connect the board, check it arrives and the watch marks it sent.
9. Tasks/alarms from the board: tick a task, let an alarm ring inside an app.
10. Battery: unplug for 1 h with always-on off, then on. Send the `[PWR]` log lines.
11. Lock/unlock the vault 10 times (unlock takes a few seconds: the key is derived again each time).

## Bluetooth security (new)
- Pairing: the watch shows the code with Pair and Cancel. Nothing pairs until you tap Pair and accept on the
  other device. Not tapping for about 30 s should end with "Pairing failed".
- Lock the vault, then trigger autofill and a passkey sign-in from the computer: nothing may be typed or signed.
  Unlock the vault and both work again.

## Voice unlock (new in 7.2, off until you switch it on)
This build checks the words only, NOT who says them: anyone who knows your PIN and says "Hi ESP" gets in.

1. Flash the wake-word model once: `pio run -e watchos -t flashmodel` (not needed with the full factory image).
2. Microphone check: `pio run -e watchos-voicediag -t upload`, `pio device monitor`, type `MICTEST`, speak.
   The left (MIC1) numbers must rise clearly above the quiet-room values without reaching 32767.
3. Type `WAKETEST`, wait for `listening`, say "Hi ESP": expect `ACCEPTED`. Then flash `-e watchos` again.
4. Settings > Voice unlock (asks for the PIN): set a Recovery code (10 digits, write it down), pass Test 3 times,
   then switch Voice unlock on.
5. Lock, unlock: PIN, wait for "Listening", say "Hi ESP". Also try silence, Cancel, PWR and the recovery code.

If unlocking ever breaks (crash or hang at "Say Hi ESP"), flash a build with `-DOS_CFG_UNLOCK_VOICE=0`:
unlock is PIN only again and your settings are kept.
