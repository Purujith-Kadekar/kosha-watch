#pragma once
// ═══════════════════════════════════════════════════════════════════════════════
//  ventuno_proto.h — wire constants of the VentunoQ companion link.
//
//  Matches the board package (watch_demo): WATCH_PROTOCOL_V1.md (snapshot, ACK, ops, INFO) and
//  PROTOCOL_V2.md + protocol_v2.py (widgets, voice notes). All integers are little-endian.
//  Where NOTES_FOR_CLAUDE.md gives different VSTART/VEND sizes (19/18 B), protocol_v2.py and
//  PROTOCOL_V2.md (16/15 B) are followed: the struct formats in the code are what goes on the air.
// ═══════════════════════════════════════════════════════════════════════════════
#include <stdint.h>

#define VL_UUID_BASE_FMT   "7a9d%04x-6b1e-4f2a-9c3d-5e8f0a1b2c3d"
#define VL_UUID_SERVICE    "7a9d0001-6b1e-4f2a-9c3d-5e8f0a1b2c3d"
#define VL_UUID_DATA       "7a9d0002-6b1e-4f2a-9c3d-5e8f0a1b2c3d"   // board -> watch  write / write-nr
#define VL_UUID_ACK        "7a9d0003-6b1e-4f2a-9c3d-5e8f0a1b2c3d"   // watch -> board  notify
#define VL_UUID_OPS        "7a9d0004-6b1e-4f2a-9c3d-5e8f0a1b2c3d"   // watch -> board  notify
#define VL_UUID_INFO       "7a9d0005-6b1e-4f2a-9c3d-5e8f0a1b2c3d"   // watch -> board  read
#define VL_UUID_VOICE      "7a9d0006-6b1e-4f2a-9c3d-5e8f0a1b2c3d"   // watch -> board  notify
#define VL_UUID_WIDGETS    "7a9d0007-6b1e-4f2a-9c3d-5e8f0a1b2c3d"   // board -> watch  write / write-nr
#define VL_UUID_VOICE_CTL  "7a9d0008-6b1e-4f2a-9c3d-5e8f0a1b2c3d"   // board -> watch  write

#define VL_MTU            247
#define VL_MAX_WRITE      244          // MTU - 3
#define VL_STALL_MS       5000         // an unfinished transfer is abandoned after this much silence

// snapshot stream (DATA characteristic)
#define VL_F_DATA         0x01   // [op][seq u16][total u16][chunk...]
#define VL_F_END          0x02   // [op][total u16][total u16][crc32 u32][length u32]     = 13 B
#define VL_F_PING         0x03   // [op]  -> answer with the current ACK
// widget stream (WIDGETS characteristic): same layouts, different type bytes
#define VL_F_WDATA        0x20
#define VL_F_WEND         0x21
#define VL_DATA_HDR       5
#define VL_END_LEN        13
// watch -> board
#define VL_OP_ACK         0x81   // [op][ok u8][rev u32][tasks u16][alarms u16]           = 10 B (ACK char)
#define VL_ACK_LEN        10
#define VL_OP_VSTART      0x10   // [op][id u32][rate u32][enc u8][chunks u16][crc32 u32] = 16 B (VOICE char)
#define VL_OP_VCHUNK      0x11   // [op][id u32][seq u16][audio...]
#define VL_OP_VEND        0x12   // [op][id u32][chunks u16][crc32 u32][bytes u32]        = 15 B
#define VL_VOICE_ENC_PCM16 1
// board -> watch
#define VL_OP_VACK        0x82   // [op][ok u8][id u32]                                   = 6 B  (VOICE_CTL)

#define VL_OPS_ADD_MAX    240    // task.add / alarm.add only (still one notify at MTU 247)
#define VL_OPS_LINE_MAX   200    // a JSON op line longer than this is refused (it must fit one notify)

// Data limits of the watch side. 32 tasks + 32 alarms with long titles is ~14 KB of JSON; the buffer is PSRAM.
#define VL_SNAPSHOT_MAX   16384
#define VL_ID_MAX         24     // board ids are short strings ("Ld326f87a6f8", "t12"); includes the NUL
