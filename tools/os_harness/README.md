# WatchOS test rigs (host)
| Target | What it proves |
|---|---|
| `Makefile.logic` → `test_logic` | crypto vectors (SHA-256/HMAC/PBKDF2/CRC), event bus, atomic storage, time, **framing reject rules**, task mirror, widget TTL, ops queue, link, **alarm no-re-ring**, device PIN + lockout, unlock chain, voice upload (congested radio, VACK, retry, resume) |
| `Makefile.logic` → `test_apps` | 2048 rules, stopwatch/timer (millis wrap), face-pack validator |
| `Makefile.os` → `os_harness` | boots the **real** shell + all six apps on LVGL with synthetic touch: PIN setup/unlock, Home/lock, vault inside the shell, alarm overlay, banners, 150-launch leak soak; writes `shots/os*.ppm` |

`./run_all.sh /path/to/lvgl-9.2.2` runs everything. LVGL 9.2.2 and ArduinoJson (bundled in `third_party/`) are the only inputs.
The harness re-execs itself with `GLIBC_TUNABLES=glibc.malloc.tcache_count=0` so the leak check sees real leaks, not glibc caches.
The original `tools/ux_harness` (your 43 vault UI checks) still passes unchanged.
