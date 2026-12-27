# Ventuno link: what the watch firmware does (v7.4)

Give this file to the Ventuno. It was written from the watch code. Where it disagrees with another document, the code wins:
`include/os/ventuno_proto.h`, `src/services/ventuno_ble.cpp`, `ventuno_link.cpp`, `ventuno_frames.cpp`, `task_mirror.cpp`,
`widget_store.cpp`, `voice_notes.cpp`.

The board is the BLE **central**, the watch is the **peripheral**. It has not yet been tested against a real board.

## Connecting

- Advertised name: `VentunoWatch`. The service UUID is in the scan response.
- MTU 247 (largest write: 244 bytes).
- Every write and the INFO read need an encrypted, bonded link (LE Secure Connections with MITM). Pair once and accept on the watch.
- Request MTU 247, pair, subscribe to ACK, OPS and VOICE, then read INFO. The watch starts sending once it has seen a
  write or an INFO read from the board (or after a short fallback delay).

UUIDs are `7a9dXXXX-6b1e-4f2a-9c3d-5e8f0a1b2c3d`:

| XXXX | Name | Direction | Type |
|---|---|---|---|
| 0001 | service | | |
| 0002 | DATA | board to watch | write, write without response |
| 0003 | ACK | watch to board | notify |
| 0004 | OPS | watch to board | notify |
| 0005 | INFO | watch to board | read |
| 0006 | VOICE | watch to board | notify |
| 0007 | WIDGETS | board to watch | write, write without response |
| 0008 | VOICE_CTL | board to watch | write |

All integers are little-endian. CRC-32 is the zlib one.

## Sending the planner (DATA) and widgets (WIDGETS)

Send the JSON in chunks, then one end frame.

| Frame | DATA type | WIDGETS type | Layout |
|---|---|---|---|
| chunk | `0x01` | `0x20` | `[type][seq u16][total_chunks u16][bytes...]` |
| end | `0x02` | `0x21` | `[type][total u16][total u16][crc32 u32][length u32]` (13 bytes) |
| ping | `0x03` | | `[0x03]`; the watch repeats its last ACK |

`seq` starts at 0. A gap, duplicate, wrong CRC or length, or 5 s of silence rejects the whole transfer and the old data stays.

ACK (10 bytes): `[0x81][ok u8][rev u32][tasks u16][alarms u16]`. A rejected widget push is also reported here with `ok = 0`.

## INFO (read)

    {"name":"VentunoWatch","fw":"7.4","rev":12,"tasks":2,"alarms":1,"bytes":345}

## Planner JSON (at most 16384 bytes, 32 tasks, 32 reminders)

"alarms" are what the watch shows as **Reminders**.

    {"v":1,"rev":12,
     "tasks":[{"id":"t1","title":"Pay bill","date":"2026-12-28","time":"17:00","done":false}],
     "alarms":[{"id":"r1","label":"Meds","kind":"daily","time":"08:00","enabled":true,"next":"2026-12-28T08:00"}]}

- `rev` is required. Both arrays are required, even when empty.
- `id` is a string of 1 to 23 printable ASCII characters, with no spaces, quotes or backslashes. Do not start an id with `w~`.
- `title` is required. Long titles and labels are cut to 47 bytes.
- `date` is `YYYY-MM-DD` or `""`; `time` is `HH:MM` or `""`.
- `kind` is `once`, `daily` or `weekly`.
- `next` is the next ring in local time, or `""`. The **board** works it out. A reminder rings (vibrates) only when `next`
  is set and reached, so send a new snapshot with the new `next` after a repeating one.

## Widgets JSON (at most 2048 bytes)

    {"rev":4,"clock":"2026-12-27T21:00:00+05:30",
     "weather":{"ok":true,"city":"Bengaluru","temp_c":22.4,"humidity":71,"wind_kmh":8,"condition":"Clear","at":"2026-12-27 20:30"},
     "next":{"title":"Pay bill","time":"17:00","date":"2026-12-28"},
     "focus":{"events":7,"off_task":2,"focus_pct":84},
     "counts":{"tasks":4,"done":1}}

Only `rev` is required. `clock` corrects the watch clock when it is more than 90 s out.

## Ops (OPS notify, one JSON object per line, at most 200 bytes)

    {"op":"task.done","id":"t1"}

`task.done`, `task.undone`, `task.del`, `alarm.on`, `alarm.off`, `alarm.del`, `voice.delete`, `want` (send the planner),
`widget.refresh` (send widgets).

There is no op reply. After applying a change, send a new snapshot. The watch resends an unconfirmed change and gives up
after 5 minutes.

## Voice notes (VOICE notify, answered on VOICE_CTL)

| Frame | Layout |
|---|---|
| start | `[0x10][id u32][rate u32][enc u8][chunks u16][crc32 u32]` (16 bytes) |
| chunk | `[0x11][id u32][seq u16][audio...]` (up to 200 audio bytes) |
| end | `[0x12][id u32][chunks u16][crc32 u32][bytes u32]` (15 bytes) |
| reply | `[0x82][ok u8][id u32]` (6 bytes), board to watch |

`enc` is **2 for MP3** (what new notes use, 16 kHz mono) and 1 for raw PCM16 (old notes). The CRC covers all audio bytes.
Reply within 10 s; the watch retries once. `voice.delete` uses the id `v<number>`.

## Not in the protocol yet

Tasks and reminders **added on the watch** stay on the watch. They are not sent to the board, and there is no `task.add`
or `alarm.add` op. Adding that needs a change on both sides.
