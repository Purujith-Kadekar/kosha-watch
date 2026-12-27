#pragma once
// ═══════════════════════════════════════════════════════════════════════════════
//  face_pack.h — watch faces as DATA (face-pack v2).
//
//  A face is JSON: a list of elements from a fixed vocabulary (ticks, numerals, hands, circle/card/pill/chip complications,
//  next-task/notification rows, activity rings, text). It is designed in Figma ("WatchOS Faces 410x502") and the SAME json
//  ships built-in (assets/faces → face_builtin_gen.cpp) and loads from  /FACES/<name>/face.json  on the SD card.
//  No scripts, no image decoding of untrusted files (icons are the baked A8 set in os_icons). The validator is strict and
//  host-tested; a bad pack is rejected whole and simply not offered.
//
//  Font ladder (size field): 0=20px  1=24px  2=28px bold  3=32px bold  4=48px bold  5=80px bold (digits only)
// ═══════════════════════════════════════════════════════════════════════════════
#include <stdint.h>
#include <stddef.h>

enum class FaceEl : uint8_t {
  Time, Date, Seconds, Battery, NextTask, Weather, Label,                       // text-ish
  Ticks, Numerals, Hands, DateWindow,                                           // analog dial
  Circle, Card, Pill, Chip, RowNext, RowNote, Rings, Link                       // complications
};
enum class FaceAlign : uint8_t { Left, Center, Right };
// Live OS data a complication can show. (names in the json: see face_src_from_name)
enum class FaceSrc : uint8_t { None, TasksTodo, AlarmNext, Weather, WeatherCond, Link, Battery, Focus, TasksDone, Timer,
                               NotesUnsent, NextTask, NextTime, LastNote, Seconds };

struct FaceRing { FaceSrc src; uint32_t color; };
struct FaceElement {
  FaceEl kind;
  int16_t x, y, w, h;               // geometry (meaning depends on kind; see docs/FACES.md)
  uint8_t size, isz;                // font ladder index; icon pixel size (0 = default)
  uint32_t color, color2;
  FaceAlign align;
  int16_t radius;                   // dial radius / ring outer radius
  char text[24], label[16], icon[8], tap[9];
  FaceSrc value, badge, dot, labelsrc;
  uint8_t nrings; FaceRing ring[3];
};
#define FACE_MAX_EL 24
#define FACE_MAX_JSON 6144
struct FaceDef { char name[24]; uint32_t bg; bool aod; int count; FaceElement el[FACE_MAX_EL]; };

// false => `why` says what is wrong; `out` is untouched.
bool face_parse(const char* json, size_t len, FaceDef* out, char* why, size_t whyCap);
bool face_icon_valid(const char* name);
bool face_tap_valid(const char* app);
FaceSrc face_src_from_name(const char* n, bool* ok);
const char* face_src_name(FaceSrc s);

const FaceDef& face_builtin(int idx);            // 0 Classic Analog, 1 Modular, 2 Rings (parsed once from the embedded json)
int  face_builtin_count();
extern const char* const os_face_json_table[];   // face_builtin_gen.cpp
extern const int os_face_json_count;
