# New user interface (LVGL) — build env `ux`

```
pio run -e ux -t upload          # new UI
pio run -e waveshare-amoled-206 -t upload   # original UI (fallback, has every feature)
```

## What changed
* **Native resolution.** LVGL draws 502x410 landscape straight onto the 410x502 AMOLED (rotated on the way out).
  Before, a 320x240 picture was scaled 1.5x, which is why text looked soft.
* **Typography:** Inter (Regular/SemiBold/Bold) at 20-80 px + a Font Awesome icon font, generated with lv_font_conv.
* **Rounded glass.** Content keeps clear of the corner arcs (checked with corner masks up to 84 px radius).
  If your glass needs more room: `-DUX_SAFE_X=56 -DUX_CORNER_R=72` in `build_flags`.
* **No back / show buttons.**
  * swipe in from the LEFT edge = back (page follows your finger, iPhone style)
  * swipe in from the RIGHT edge = forward to the page you just left
  * tap a hidden value to reveal it (hides again after 8 s)
  * long titles/values scroll like an Android marquee
* **Kinetic scrolling** with momentum for lists and the filter chips; no scroll buttons.
* **Lock screen:** clock + date on the left, keypad on the right, shake on a wrong PIN, lockout countdown,
  slide-up unlock and slide-down lock transitions.
* **Bluetooth typing** runs in the background task, so the UI never freezes while a password is typed.
* All the power work (screen timeout, BLE modem sleep, codec off, PMU power-off) applies here too.

## Screens in this build
Lock/PIN, Vault list (All / Favorites / Logins / Cards / IDs / Notes / Trash), entry detail for all four
entry types (reveal, type login, per-field type buttons, live TOTP with countdown ring, expandable notes),
Bluetooth pairing prompt, toasts.

## NOT in the new UI yet (use the original env for these)
Settings (change PIN, auto-lock, theme, brightness), set time, add/edit/delete/favorite entries, search,
BOOT-button pattern unlock, USB dashboard mode, QR screens. These are next, in this order.
Default PIN on a fresh flash is still **1234** — change it with the original env until Settings is ported.

## Tuning
`ux_theme.cpp`: palette (3 themes), `ux_port.cpp`: strip height / scroll feel, `ux_widgets.cpp`: marquee speed/delay,
`ux_nav.cpp`: swipe commit distance, parallax, durations.

## Test harness (no hardware needed)
`tools/ux_harness/` builds this exact UI on a PC against fake vault data, drives touches/swipes/time and writes
screenshots with the rounded corners masked. See the header of its Makefile.
