# Watch faces — design → code

**Figma:** https://www.figma.com/design/WBT108ooaLBA6rMEoCGYrZ  ("WatchOS Faces 410x502": three 410×502 pure-black frames).
Designed on the firmware's real font ladder (20 / 24 / 28b / 32b / 48b / 80b-digits), so what is approved is what the watch draws.

| Figma frame | json (built-in = SD-pack format) | What it shows |
|---|---|---|
| Face 1 · Classic Analog | `assets/faces/classic_analog.json` | 60 ticks, 1–12 numerals, hour/minute hands, orange second hand that **sweeps continuously**, date window, **Tasks** circle with red badge, **Settings gear** circle (tap → Setup), **timer chip** (`SET 5:00` → `LEFT 4:12` while running) |
| Face 2 · Modular Digital | `assets/faces/modular.json` | date, link + battery, 80 px time, three cards (**tasks** w/ badge · **next alarm** · **weather**), **next-task row**, **notification strip** (last event, e.g. "Voice note sent · 2m") |
| Face 3 · Rings | `assets/faces/rings.json` | focus / tasks-done / battery rings, time + date in the centre, three pills (tasks w/ badge · alarm · weather) |

`tools/assets/gen_faces.py` embeds those json files into the firmware (`face_builtin_gen.cpp`) — the files in `assets/faces/` are the single
source of truth and are validated by the same parser that loads SD packs. Copy one into `/FACES/<name>/face.json` on the SD card to make your own.

## Behaviour (all implemented + tested)
* **Live data** every second from the OS: tasks to do, next alarm, weather (never shown if older than 3 h), link state, battery, focus,
  running timer, unsent voice notes, last notice. Nothing is faked when data is missing — complications show `--`.
* **Privacy:** while the watch is locked no task title, note text or next-time is shown (row shows *Locked* / *New activity*); badges show counts only.
* **Tap a complication:** unlocked → opens the app (`tap` field); locked → starts the PIN flow, never opens an app.
* **Swipe left** on any face → glance page (weather / next / focus / link).
* Faces apply at the next lock (Setup → Faces, or SD packs).

## Rendering budget (ESP32-S3)
* No images except the baked **A8 icon set** (17 masks, 17 KB flash, `tools/assets/gen_icons.py`, same SVG geometry as the Figma icons;
  tinted at run time with image recolor → one asset serves every colour; no decoder, no image cache, no PSRAM).
* Ticks = **one** object drawn by a draw callback (not 60 widgets). The **second hand sweeps continuously** (25 fps, one widget, tight bounding box):
  a software clock phase-locked to the RTC (RTC polled 4×/s only to detect second flips, small correction per flip, never moves backwards,
  no work at all while the screen is off or in AOD). Hour/minute hands creep once per second.
* Text/badges only touch LVGL when their value actually changed; no blur, no full-screen images, no extra draw buffers.

## Element reference (json)
Canvas 410×502. `size` = font ladder 0..5. Colours `#RRGGBB`.
| type | key fields |
|---|---|
| `time` `date` `seconds` `next_task` `weather` `label` | `x y size color align text` (x,y = centre of the text line) |
| `battery` | `x y icon:"battery" isz size color` (icon tinted green/orange/red by level) |
| `link` | `x y icon:"bt" isz value:"link"` (value shows the state text) `tap` |
| `ticks` | `x y radius color(hour) color2(minute)` |
| `numerals` | `x y radius size color` |
| `hands` | `x y radius color color2(second hand + pin)` |
| `date_window` | `x y color(day-of-week) color2(day)` |
| `circle` | `x y w color icon isz badge dot tap` |
| `card` | `x y w h color icon isz value label labelsrc badge tap` |
| `pill` | `x y w h color icon isz value badge tap` |
| `chip` | `x y w h color color2(bg) icon isz value label tap` (`value:"timer"` makes label SET/LEFT automatic) |
| `row_next` | `x y w h color tap` · `row_note`: `x y w h color color2 icon isz tap` |
| `rings` | `x y radius w rings:[{src,color}×1..3]` (outer ring radius, stroke w, 4 px gap) |
Sources: `tasks_todo alarm_next weather weather_cond link battery focus tasks_done timer notes_unsent next_task next_time last_note seconds`.
Icons: `tasks mail timer bt cloud alarm mic battery gear`. A Bluetooth icon is a *status* indicator (no `tap`); the Settings button is the gear. Taps: `tasks notes clock 2048 settings vault`.

## Adding an icon
Add its 24×24 stroke SVG to `tools/assets/gen_icons.py` (ICONS + SIZES), run it, and it appears in the validator, the renderer and the SD-pack vocabulary.
