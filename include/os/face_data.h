#pragma once
// face_data.h — what the complications show. Pure functions over a FaceData snapshot (host-tested); the shell fills FaceData
// from the kernel singletons once per second. Privacy: while the device is LOCKED no task/notification text is exposed —
// only counts and generic words.
#include <stdint.h>
#include <stddef.h>
#include "os/face_pack.h"
#include "os/os_config.h"
#include "os/ventuno_link.h"

struct FaceData {
  bool unlocked = false, synced = false;
  int todo = 0, doneN = 0, totalN = 0;
  bool haveAlarm = false; char alarm[8] = "";            // "08:30"
  bool weatherFresh = false; int tempC = 0; char cond[16] = "";
  OsLinkState link = OsLinkState::Off;
  int battery = 0; bool charging = false;
  bool haveFocus = false; int focus = 0;
  bool timerRunning = false; uint32_t timerMs = 0;        // remaining if running, else the preset length
  int notesUnsent = 0;
  bool haveNext = false; char nextTitle[OS_TITLE_MAX] = ""; char nextTime[8] = "";
  bool haveNote = false; char lastNote[40] = ""; int lastNoteAgeMin = 0;
  int second = 0;                                         // 0..59 (Seconds ring)
};
// Text for a source; always writes something printable ("--" when unknown). Returns `out`.
const char* face_src_text(FaceSrc s, const FaceData& d, char* out, size_t cap);
// Badge: count to show in the red badge, or -1 / 0 = hide.
int  face_src_count(FaceSrc s, const FaceData& d);
// Ring fill 0..100 (-1 = unknown, drawn empty).
int  face_src_pct(FaceSrc s, const FaceData& d);
// Status dot colour for a source: 0 grey, 1 green, 2 orange, 3 red.
int  face_src_dot(FaceSrc s, const FaceData& d);
const char* face_link_text(OsLinkState s);
void face_fmt_mmss(char* out, size_t cap, uint32_t ms);
