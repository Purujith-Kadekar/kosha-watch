# To-do — see ROADMAP.md for requirements, findings, design notes and open decisions

## Done (this build)
- [x] PORTRAIT re-layout of every screen (410x502 native, no rotation, straight DMA flush)
- [x] 60 Hz pipeline (16 ms refresh, task yields per lv_timer_handler) + ux_port_fps() counter
- [x] Faster back-swipe (grab 6 px, commit 28 %/flick, settle 90-240 ms) + spring animations
- [x] Tap-vs-scroll gate on every tappable (14 px slack, scroll-detect, elastic tolerance) — automated tests PASS
- [x] Scrambled keypad on every lock-screen build (Fisher-Yates / esp_random)
- [x] Haptic patterns on GPIO18 (tick/click/back/ok/error/lock) + Settings toggle
- [x] Control panel: swipe down from the top edge; BT, Lock, AOD, brightness, Dashboard/AP/Settings
- [x] PWR short-press = lock + screen off; hold 5 s = PMU power-off; BOOT wake
- [x] Auto-lock fix: counts real input only (no more animation-driven unlock)
- [x] AOD: dim 1-fps clock layer, enters on screen-off when enabled, any touch wakes
- [x] IST everywhere via one now() (UTC+330): lock clock, title bars, AOD, time bar — TOTP stays UTC
- [x] AP + Dashboard modes on the ORIGINAL deferred mechanism (TEARDOWN_OLD -> INIT_NEW), AP owns BLE suspend
- [x] Settings page: theme, auto-lock, haptics, brightness, set-time help
- [x] Entry name limit raised 31 -> 63 chars (wire, storage, SD-load all sizeof-driven)
- [x] Exclusive RTC setter sketch: set/setutc/epoch/build/show/verify/tz + PC script (second-exact)
- [x] Host test harness: 46 screenshots, unlock/filters/detail/swipes/panel/settings flows + tap-vs-scroll tests

## Waiting on you (hardware)
- [ ] Flash `pio run -e ux -t upload`, test: portrait feel, swipe speed, haptics, panel, IST clock
- [ ] Run tools/rtc_setter (set + verify), confirm the clock and 2FA codes
- [ ] Battery pass: check the serial [PWR]/fps log; then tune AOD brightness / sleep

## Next in the vault app (after your test round)
- [ ] On-device PIN change + set-time entry UI (currently: Serial T<epoch> / rtc_setter)
- [ ] Add/edit/delete/favorite/search + on-screen keyboard (marquee-safe, 63-char names)

## Phase 2/3 — platform + Watch OS (docs/OS_DESIGN.md has the full notes)
- [ ] touch / display / motion / haptic / power services; AOD polish; tap-off; raise-wake
- [ ] home gesture, BOOT = watch face, watch faces, widget pages, app drawer
- [ ] Ventuno Q BLE sync; reminders engine + notifications
- [ ] wake word + voice tiers; Voice Notes; Reminders UI; games; steps
