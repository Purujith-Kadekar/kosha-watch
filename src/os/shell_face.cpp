// Watch face renderer (face-pack v2). Builds LVGL widgets from a validated FaceDef, designed in Figma
// ("WatchOS Faces 410x502"), and refreshes them once a second from live OS data (face_data).
//
// Memory/CPU rules (ESP32-S3): no images except the baked A8 icon set (flash, no decoder/cache), no full-screen buffers,
// ticks are ONE object drawn by a draw callback (not 60 widgets), the seconds hand is the only continuous animation
// (tight bounding box), everything else only touches LVGL when its value actually changed.
//
// Pager: face, then one widget per page (Weather, Stopwatch, Tasks, Reminders). Sheets (face_sheets.cpp) open over it.
// Timers: none run while the face page is covered by another page; the seconds hand also stops on widget pages.
#include "os/os_psram.h"
#include "os/shell.h"
#include "os/face_pack.h"
#include "os/face_data.h"
#include "os/os_icons.h"
#include "os/widget_store.h"
#include "os/task_mirror.h"
#include "os/os_security.h"
#include "os/os_storage.h"
#include "os/os_events.h"
#include "os/os_time.h"
#include "os/os_timers.h"
#include "os/os_util.h"
#include "os/os_port.h"
#include "os/face_sheets.h"
#include "os/os_hardware.h"
#include "ux_widgets.h"
#include "ux_nav.h"
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <dirent.h>

namespace {
const lv_font_t* fsz(int s) {
  switch (s) { case 0: return UX_F_CAPTION; case 1: return UX_F_SMALL; case 2: return UX_F_BODY_B; case 3: return UX_F_HEAD; case 4: return UX_F_BIG; default: return UX_F_CLOCK; }
}
const char* DAYS[7] = {"SUN", "MON", "TUE", "WED", "THU", "FRI", "SAT"};
const char* MONS[12] = {"JAN", "FEB", "MAR", "APR", "MAY", "JUN", "JUL", "AUG", "SEP", "OCT", "NOV", "DEC"};
const uint32_t CARD = 0x1C1C1E, RED = 0xFF453A, GREY = 0x8E8E93;

struct El { lv_obj_t* o[8] = {nullptr}; lv_point_precise_t pts[3][2]; int lastBadge = -2; int lastPct[3] = {-2, -2, -2}; };
struct TickSpec { int R; uint32_t hour, minute; };
enum { W_WEATHER = 0, W_STOPWATCH, W_TASKS, W_REMIND, W_COUNT };
const int ROWS = 5;
struct Widget { lv_obj_t *title, *big, *line[3], *foot, *rowT[ROWS], *rowW[ROWS], *btnA, *btnB; };
// What one half (or all) of the live row under the dial shows. It replaces the old "SET 5:00" chip.
enum class Live : uint8_t { Hidden, Idle, Timer, TimerPaused, Stopwatch, StopwatchPaused, Due, Ring };
struct FaceUI {
  FaceDef def; El el[FACE_MAX_EL];
  lv_obj_t *page, *pager, *fp;
  Widget w[W_COUNT]; lv_obj_t* wpg[W_COUNT]; bool filled = false;   // widget contents exist only while in use
  lv_timer_t* tick = nullptr; uint32_t lastRun = 0; bool dark = false;
  // double-tap on the face background
  lv_point_t downPt{0, 0}, tapPt{0, 0}; uint32_t tapAt = 0; bool tapArmed = false;
  // continuous second-hand sweep: a software clock phase-locked to the RTC (the RTC only has 1 s resolution)
  int handsIdx = -1; lv_timer_t* handTimer = nullptr;
  bool phaseInit = false, locked = false; int sec0 = 0, rtcSec = 0; uint32_t t0 = 0, lastPoll = 0;   // second `s` began at t0 + (s - sec0) * 1000 ms
  bool asleep = false; uint32_t lastFrame = 0; int32_t slew = 0;   // slew: phase error still to be worked off, ms
  // live row
  int liveIdx = -1; lv_timer_t* liveTimer = nullptr; Live seg[2] = {Live::Hidden, Live::Hidden}; uint32_t segHash[2] = {0, 0}; OsDue due{};
  lv_timer_t* swTimer = nullptr;                                   // stopwatch widget, only while it runs on screen
  int lastWhole = -1; float lastDeg = -1000;
};
FaceUI* g_face = nullptr;
int g_shiftX = 0, g_shiftY = 0;                                   // AOD burn-in offset (os_aod)

lv_color_t C(uint32_t rgb) { return lv_color_hex(rgb); }
// Every LVGL setter invalidates, even with an unchanged value, so all per-second updates go through these guards.
// (The text is compared by hash: a truncated LV_LABEL_LONG_DOT label does not return the string it was given.)
void set_text(lv_obj_t* l, const char* t) {
  if (!l) return;
  uint32_t h = 2166136261u; for (const char* c = t; *c; c++) h = (h ^ (uint8_t)*c) * 16777619u;
  if ((uint32_t)(uintptr_t)lv_obj_get_user_data(l) == h) return;
  lv_obj_set_user_data(l, (void*)(uintptr_t)h); lv_label_set_text(l, t);
}
void set_fg(lv_obj_t* o, lv_color_t c) { if (!lv_color_eq(lv_obj_get_style_text_color(o, LV_PART_MAIN), c)) lv_obj_set_style_text_color(o, c, 0); }
void set_bg(lv_obj_t* o, lv_color_t c) { if (!lv_color_eq(lv_obj_get_style_bg_color(o, LV_PART_MAIN), c)) lv_obj_set_style_bg_color(o, c, 0); }
void set_recolor(lv_obj_t* o, lv_color_t c) { if (!lv_color_eq(lv_obj_get_style_image_recolor(o, LV_PART_MAIN), c)) lv_obj_set_style_image_recolor(o, c, 0); }
void set_hidden(lv_obj_t* o, bool h) { if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN) != h) { if (h) lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN); else lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN); } }

// ── data ──────────────────────────────────────────────────────────────────────
void collect(FaceData& d) {
  UxClock c = ux_backend().now();
  d.second = c.valid ? c.second : 0;
  d.unlocked = osSecurity.unlocked(); d.synced = taskMirror.hasData();
  d.totalN = taskMirror.taskCount(); d.todo = taskMirror.pendingTasks(); d.doneN = d.totalN - d.todo;
  int64_t best = 0;
  for (int i = 0; i < taskMirror.alarmCount(); i++) { OsAlarmRec a; if (taskMirror.alarmAt(i, &a) && a.enabled && a.nextLocal > 0 && (!best || a.nextLocal < best)) { best = a.nextLocal; os_strlcpy(d.alarm, sizeof d.alarm, a.time); d.haveAlarm = true; } }
  OsWidgets w = widgetStore.get();
  if (widgetStore.weatherState(os_time_local_seconds()) == OsWeatherState::Fresh) { d.weatherFresh = true; d.tempC = (int)lroundf(w.weather.tempC); os_strlcpy(d.cond, sizeof d.cond, w.weather.condition); }
  d.link = ventunoLink.state();
  UxBattery b = ux_backend().battery(); d.battery = b.percent; d.charging = b.charging;
  if (w.focus.have) { d.haveFocus = true; d.focus = w.focus.focusPct; }
  uint32_t now = os_millis(); CountdownTimer& cd = os_countdown();
  d.timerRunning = cd.running(); d.timerMs = cd.running() ? cd.remaining(now) : (cd.total() ? cd.total() : 5 * 60000u);
  d.notesUnsent = voiceNotes.unsentCount();
  if (w.next.have) { d.haveNext = true; os_strlcpy(d.nextTitle, sizeof d.nextTitle, w.next.title); os_strlcpy(d.nextTime, sizeof d.nextTime, w.next.time); }
  else for (int i = 0; i < taskMirror.taskCount(); i++) { OsTask t; if (taskMirror.taskAt(i, &t) && !t.done) { d.haveNext = true; os_strlcpy(d.nextTitle, sizeof d.nextTitle, t.title); os_strlcpy(d.nextTime, sizeof d.nextTime, t.time); break; } }
  uint32_t age = 0; d.haveNote = os_last_notice(d.lastNote, sizeof d.lastNote, &age); d.lastNoteAgeMin = (int)(age / 60);
}

// ── tiny widget helpers ───────────────────────────────────────────────────────
lv_obj_t* box(lv_obj_t* par, int x, int y, int w, int h, int radius, uint32_t bg) {
  lv_obj_t* o = ux_plain(par, x, y, w, h);
  lv_obj_add_flag(o, LV_OBJ_FLAG_OVERFLOW_VISIBLE);
  lv_obj_set_style_radius(o, radius, 0);
  if (bg != 0xFFFFFFFF) { lv_obj_set_style_bg_color(o, C(bg), 0); lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0); }
  return o;
}
lv_obj_t* lbl(lv_obj_t* par, const char* t, const lv_font_t* f, uint32_t col, int x, int y) {
  lv_obj_t* l = ux_label(par, t, f, C(col)); lv_obj_set_pos(l, x, y); return l;
}
lv_obj_t* lbl_fit(lv_obj_t* par, const char* t, const lv_font_t* f, uint32_t col, int x, int y, int w) {   // single line, dotted
  lv_obj_t* l = lbl(par, t, f, col, x, y); lv_obj_set_size(l, w > 0 ? w : 1, lv_font_get_line_height(f)); lv_label_set_long_mode(l, LV_LABEL_LONG_DOT); return l;
}
lv_obj_t* badge(lv_obj_t* par, int x, int y, uint32_t ringCol) {
  lv_obj_t* b = box(par, x, y, 34, 34, 17, RED);
  lv_obj_set_style_border_width(b, 3, 0); lv_obj_set_style_border_color(b, C(ringCol), 0);
  lv_obj_t* l = ux_label(b, "0", UX_F_CAPTION, lv_color_white()); lv_obj_center(l);
  return b;
}
void badge_set(lv_obj_t* b, int n) {
  if (n <= 0) { set_hidden(b, true); return; }
  char t[8]; if (n > 99) snprintf(t, sizeof t, "99+"); else snprintf(t, sizeof t, "%d", n);
  set_text(lv_obj_get_child(b, 0), t); lv_obj_center(lv_obj_get_child(b, 0)); set_hidden(b, false);
}
uint32_t dim(uint32_t rgb, int pct) { int r = (rgb >> 16 & 255) * pct / 100, g = (rgb >> 8 & 255) * pct / 100, b = (rgb & 255) * pct / 100; return (uint32_t)(r << 16 | g << 8 | b); }
uint32_t dot_color(int s) { return s == 1 ? 0x34C759 : s == 2 ? 0xFF9F0A : s == 3 ? 0xFF453A : 0x636366; }

void face_tap(void* ctx) {
  if (!g_face || ux_nav_busy()) return;
  int i = (int)(intptr_t)ctx; const char* to = g_face->def.el[i].tap;
  if (!strcmp(to, "tasks")) { os_haptic(OsHaptic::Click); os_sheet_today(g_face->page); }   // read-only, so no PIN
  else os_face_open_app(to);
}
void show_stopwatch_page();
void live_tap(void* ctx) {
  FaceUI* f = g_face;
  if (!f || ux_nav_busy()) return;
  const Live k = f->seg[(int)(intptr_t)ctx];
  os_haptic(OsHaptic::Click);
  switch (k) {
    case Live::Idle: os_sheet_quick_timer(f->page); break;
    case Live::Timer: case Live::TimerPaused: os_sheet_timer_control(f->page); break;
    case Live::Stopwatch: case Live::StopwatchPaused: show_stopwatch_page(); break;
    case Live::Due: os_sheet_due(f->page, f->due); break;
    case Live::Ring: { const char* l = os_ring_label(); os_sheet_ringing(f->page, l ? l : "Timer done"); break; }
    default: break;
  }
}
void make_tappable(FaceUI* f, int i, lv_obj_t* o) {
  if (!f->def.el[i].tap[0]) return;
  lv_obj_add_flag(o, LV_OBJ_FLAG_CLICKABLE); ux_tappable(o, face_tap, (void*)(intptr_t)i);
}

// ── analog parts ──────────────────────────────────────────────────────────────
void ticks_draw(lv_event_t* e) {
  lv_layer_t* layer = lv_event_get_layer(e); lv_obj_t* o = (lv_obj_t*)lv_event_get_target(e); TickSpec* t = (TickSpec*)lv_event_get_user_data(e);
  lv_area_t a; lv_obj_get_coords(o, &a);
  float cx = (a.x1 + a.x2 + 1) / 2.0f, cy = (a.y1 + a.y2 + 1) / 2.0f;
  for (int i = 0; i < 60; i++) {
    bool big = i % 5 == 0; float ang = i * 6 * 3.14159265f / 180.0f, r0 = (float)t->R, r1 = r0 - (big ? 24 : 11);
    float s = sinf(ang), k = cosf(ang), x1 = cx + s * r0, y1 = cy - k * r0, x2 = cx + s * r1, y2 = cy - k * r1;
    const lv_area_t& clip = layer->_clip_area;              // the second hand dirties a small box 25x/s: skip ticks outside it
    if (fminf(x1, x2) - 4 > clip.x2 || fmaxf(x1, x2) + 4 < clip.x1 || fminf(y1, y2) - 4 > clip.y2 || fmaxf(y1, y2) + 4 < clip.y1) continue;
    lv_draw_line_dsc_t d; lv_draw_line_dsc_init(&d);
    d.color = C(big ? t->hour : t->minute); d.width = big ? 5 : 2; d.opa = LV_OPA_COVER;
    d.p1.x = x1; d.p1.y = y1; d.p2.x = x2; d.p2.y = y2;
    lv_draw_line(layer, &d);
  }
}
void ticks_del(lv_event_t* e) { delete (TickSpec*)lv_event_get_user_data(e); }

void hand_line(lv_obj_t* ln, lv_point_precise_t* pts, float x1, float y1, float x2, float y2, int wpx) {
  int pad = wpx / 2 + 2;
  int minx = (int)floorf(fminf(x1, x2)) - pad, miny = (int)floorf(fminf(y1, y2)) - pad, maxx = (int)ceilf(fmaxf(x1, x2)) + pad, maxy = (int)ceilf(fmaxf(y1, y2)) + pad;
  lv_obj_set_pos(ln, minx, miny); lv_obj_set_size(ln, maxx - minx, maxy - miny);     // tight box: dirty area stays small
  pts[0] = {(lv_value_precise_t)(x1 - minx), (lv_value_precise_t)(y1 - miny)}; pts[1] = {(lv_value_precise_t)(x2 - minx), (lv_value_precise_t)(y2 - miny)};
  lv_line_set_points(ln, pts, 2);
}
void place_hand(El& el, int k, int cx, int cy, float deg, float len, float tail, int w) {
  float a = deg * 3.14159265f / 180.0f;
  hand_line(el.o[k], el.pts[k], cx - sinf(a) * tail, cy + cosf(a) * tail, cx + sinf(a) * len, cy - cosf(a) * len, w);
}
void draw_hm(FaceUI* f, int hour, int minute, int second) {
  const FaceElement& e = f->def.el[f->handsIdx]; El& el = f->el[f->handsIdx]; float R = e.radius;
  (void)second;                                                   // whole minutes, as on the AOD: hands never move in the transition
  float h = (hour % 12) * 30 + minute * 0.5f, m = minute * 6.0f;
  place_hand(el, 0, e.x, e.y, h, R * 0.50f, 16, 13); place_hand(el, 1, e.x, e.y, m, R * 0.80f, 16, 9);
}
void draw_sec(FaceUI* f, float deg) {
  const FaceElement& e = f->def.el[f->handsIdx]; El& el = f->el[f->handsIdx];
  place_hand(el, 2, e.x, e.y, deg, e.radius * 0.925f, 36, 3);
  f->lastDeg = deg;
}
// The wall clock in whole seconds of the day, read straight from the RTC. NOT ux_backend().now(): that is cached for
// 500 ms, which is too coarse to find where a second begins.
int rtc_second() {
  const int64_t ls = os_time_local_seconds();
  return ls ? (int)(ls % 86400) : -1;
}
// First frame after the face was not being drawn (AOD, screen off, another page) or right after it was built.
// The software clock is kept if it still agrees with the RTC's current second (the usual case); otherwise it restarts
// mid-second. Either way the hand is in the right second at once; the next flip gives the exact sub-second phase.
void hands_resync(FaceUI* f, uint32_t now, int rs) {
  int into = 500;                                                          // ms into second `rs`
  if (f->phaseInit) {
    const int64_t predicted = (int64_t)f->sec0 * 1000 + (int32_t)(now - f->t0) - (int64_t)rs * 1000;
    if (predicted >= 0 && predicted < 1000) into = (int)predicted;
  }
  f->phaseInit = true; f->locked = false; f->slew = 0;
  f->sec0 = f->rtcSec = rs; f->t0 = now - (uint32_t)into;
  f->lastPoll = f->lastFrame = now; f->lastDeg = -1000; f->lastWhole = -1;    // draw where it belongs, even "backwards"
}
// Runs every 60 ms while the face is visible: the ONLY continuously animated widget on the face.
// The RTC is polled to detect second flips; the sub-second position comes from millis(). A phase error is worked off
// by running the hand up to 50% fast or slow, so it never stops, jumps or runs backwards. Until the first flip after a
// resync the RTC is polled on every frame (error known within one frame), then 4x/s.
void hands_timer(lv_timer_t* t) {
  FaceUI* f = (FaceUI*)lv_timer_get_user_data(t);
  if (f->handsIdx < 0) return;
  if (!os_face_visible()) { f->asleep = true; return; }                     // screen dark / AOD: no work at all
  const uint32_t now = os_millis();
  if (!f->phaseInit || f->asleep || (uint32_t)(now - f->lastFrame) > 400) {
    const int rs = rtc_second();
    if (rs < 0) return;
    f->asleep = false; hands_resync(f, now, rs);
  } else if (!f->locked || (uint32_t)(now - f->lastPoll) >= 250) {
    const uint32_t gap = now - f->lastPoll; f->lastPoll = now;
    const int rs = rtc_second();
    if (rs >= 0 && rs != f->rtcSec) {
      const int delta = rs - f->rtcSec; f->rtcSec = rs;
      const uint32_t boundary = now - gap / 2;                             // the flip happened since the previous poll
      const int32_t err = (int32_t)(boundary - (f->t0 + (uint32_t)((rs - f->sec0) * 1000)));
      if (delta < 0 || delta > 2 || err > 1100 || err < -1100) { f->sec0 = rs; f->t0 = boundary; f->slew = 0; f->lastDeg = -1000; }   // clock was set / midnight
      else f->slew = f->locked ? err / 4 : err;
      f->locked = true;
    }
  }
  const int32_t half = (int32_t)(now - f->lastFrame) / 2; f->lastFrame = now;
  const int32_t step = f->slew > half ? half : f->slew < -half ? -half : f->slew;
  f->t0 += (uint32_t)step; f->slew -= step;
  int64_t ms = (int64_t)f->sec0 * 1000 + (int32_t)(now - f->t0);
  if (ms < 0) ms += 86400000LL;
  int whole = (int)((ms / 1000) % 86400);
  if (whole / 60 != f->lastWhole) { f->lastWhole = whole / 60; draw_hm(f, whole / 3600, whole / 60 % 60, 0); }   // hour/minute step 1x per minute
  float deg = (float)(ms % 60000) * 0.006f;                                // 360 deg per 60 s, continuous
  if (f->lastDeg < -500) { draw_sec(f, deg); return; }
  float d = deg - f->lastDeg; if (d > 180.0f) d -= 360.0f; else if (d < -180.0f) d += 360.0f;      // signed shortest difference
  if (d < 0 && d > -4.0f) return;                                          // phase correction wanted to step BACK a hair: hold until time catches up (never reverse)
  if (d >= 0.2f || d < 0) draw_sec(f, deg);                                // skip sub-0.2 deg changes: no pointless redraws
}
float os_face_probe_second_deg_impl(FaceUI* f) { return f ? f->lastDeg : -1; }

// ── live row ────────────────────────────────────────────────────────────────
void fmt_elapsed(char* out, size_t n, uint32_t sec) {
  if (sec >= 3600) snprintf(out, n, "%u:%02u:%02u", (unsigned)(sec / 3600), (unsigned)(sec / 60 % 60), (unsigned)(sec % 60));
  else snprintf(out, n, "%u:%02u", (unsigned)(sec / 60), (unsigned)(sec % 60));
}
// One pill of the row: icon, text, grey suffix, centred. LVGL is only touched when something visible changed.
void live_seg(FaceUI* f, int k, Live kind, int x, int w, const char* text, const char* suffix) {
  El& el = f->el[f->liveIdx]; const FaceElement& e = f->def.el[f->liveIdx];
  lv_obj_t *seg = el.o[1 + k], *lab = el.o[3 + k], *hold = el.o[6 + k], *suf = k == 0 ? el.o[5] : nullptr;
  f->seg[k] = kind;
  uint32_t h = 2166136261u;
  auto mix = [&](const char* c) { for (; *c; c++) h = (h ^ (uint8_t)*c) * 16777619u; h = h * 31 + 7; };
  mix(text); mix(suffix); h = (h ^ (uint32_t)kind) * 16777619u; h = (h ^ (uint32_t)(x * 512 + w)) * 16777619u;
  if (h == f->segHash[k]) return;
  f->segHash[k] = h;
  set_hidden(seg, kind == Live::Hidden);
  if (kind == Live::Hidden) return;
  lv_obj_set_pos(seg, x, 0); lv_obj_set_size(seg, w, e.h);
  const int is = e.isz ? e.isz : 30;
  lv_obj_clean(hold);
  if (kind == Live::Stopwatch || kind == Live::StopwatchPaused) lv_obj_center(ux_icon(hold, UX_I_CLOCK, UX_ICON_S, C(e.color)));
  else os_icon_obj(hold, kind == Live::Due || kind == Live::Ring ? "alarm" : "timer", is, C(e.color));
  lv_point_t ts, ss = {0, 0};
  lv_text_get_size(&ts, text, UX_F_SMALL, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
  if (suffix[0]) lv_text_get_size(&ss, suffix, UX_F_CAPTION, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
  const int gap = 8, extra = suffix[0] && suf ? ss.x + gap : 0, room = w - 2 * 10 - is - gap - extra;
  const int tw = ts.x < room ? ts.x : room;                                 // a long reminder name gets dots
  const int left = (w - (is + gap + tw + extra)) / 2;
  lv_obj_set_pos(hold, left, (e.h - is) / 2);
  lv_label_set_text(lab, text); lv_obj_set_size(lab, tw, lv_font_get_line_height(UX_F_SMALL));
  lv_obj_set_pos(lab, left + is + gap, (e.h - lv_font_get_line_height(UX_F_SMALL)) / 2);
  if (suf) { lv_label_set_text(suf, suffix); set_hidden(suf, !suffix[0]); lv_obj_set_pos(suf, left + is + gap + tw + gap, (e.h - lv_font_get_line_height(UX_F_CAPTION)) / 2); }
}
// Priority: ringing alert, reminder due within 10 minutes, running/paused timer and/or stopwatch, "Set Timer".
void update_live(FaceUI* f) {
  if (f->liveIdx < 0) return;
  const FaceElement& e = f->def.el[f->liveIdx];
  const uint32_t now = os_millis();
  CountdownTimer& cd = os_countdown(); Stopwatch& sw = os_stopwatch();
  uint32_t next = 0;                                       // ms until something shown changes; 0 = nothing is counting
  auto soon = [&](uint32_t ms) { if (!next || ms < next) next = ms; };
  const char* ring = os_ring_label(); if (!ring && os_clock_alerting()) ring = "Timer done";
  if (ring) { live_seg(f, 0, Live::Ring, 0, e.w, ring, "tap to stop"); live_seg(f, 1, Live::Hidden, 0, 0, "", ""); }
  else if (os_due_soon(&f->due)) {
    char in[20]; snprintf(in, sizeof in, "in %d min", f->due.minutes);
    live_seg(f, 0, Live::Due, 0, e.w, f->due.label, in); live_seg(f, 1, Live::Hidden, 0, 0, "", "");
  } else {
    const uint32_t left = cd.remaining(now), elapsed = sw.elapsed(now);
    const bool timer = cd.running() || (cd.total() && left && left < cd.total());
    const bool watch = sw.running() || elapsed > 0;
    char t[16] = "", s[16] = "";
    if (timer) { fmt_elapsed(t, sizeof t, (left + 999) / 1000); if (cd.running() && left) soon((left - 1) % 1000 + 1); }
    if (watch) { fmt_elapsed(s, sizeof s, elapsed / 1000); if (sw.running()) soon(1000 - elapsed % 1000); }
    const Live tk = cd.running() ? Live::Timer : Live::TimerPaused, sk = sw.running() ? Live::Stopwatch : Live::StopwatchPaused;
    if (timer && watch) {
      const int half = (e.w - 8) / 2;
      live_seg(f, 0, tk, 0, half, t, ""); live_seg(f, 1, sk, half + 8, half, s, "");
    } else {
      if (timer) live_seg(f, 0, tk, 0, e.w, t, cd.running() ? "" : "paused");
      else if (watch) live_seg(f, 0, sk, 0, e.w, s, sw.running() ? "" : "stopped");
      else live_seg(f, 0, Live::Idle, 0, e.w, "Set Timer", "");
      live_seg(f, 1, Live::Hidden, 0, 0, "", "");
    }
  }
  if (!f->liveTimer) return;
  if (next) { lv_timer_set_period(f->liveTimer, next + 15); lv_timer_reset(f->liveTimer); lv_timer_resume(f->liveTimer); }
  else lv_timer_pause(f->liveTimer);
}
void live_cb(lv_timer_t* t) {
  FaceUI* f = (FaceUI*)lv_timer_get_user_data(t);
  if (os_face_visible() && !os_sheet_is_open()) update_live(f);
  else lv_timer_pause(t);                                  // the 1 Hz tick restarts it
}

// ── refresh ───────────────────────────────────────────────────────────────────
void refresh_face(FaceUI* f) {
  UxClock c = ux_backend().now(); FaceData d; collect(d); char b[64], b2[48];
  for (int i = 0; i < f->def.count; i++) {
    const FaceElement& e = f->def.el[i]; El& el = f->el[i];
    switch (e.kind) {
      case FaceEl::Time: { char sub[8] = ""; if (c.valid) ux_format_time(b, sizeof b, c.hour, c.minute, sub, sizeof sub); else snprintf(b, sizeof b, "--:--");
        set_text(el.o[0], b); set_text(el.o[1], sub); set_hidden(el.o[1], !sub[0]); break; }
      case FaceEl::Date: if (c.valid) snprintf(b, sizeof b, "%s %d %s", DAYS[c.weekday % 7], c.day, MONS[(c.month - 1) % 12]); else snprintf(b, sizeof b, "SET THE TIME"); set_text(el.o[0], b); break;
      case FaceEl::Seconds: snprintf(b, sizeof b, "%02d", c.valid ? c.second : 0); set_text(el.o[0], b); break;
      case FaceEl::NextTask: face_src_text(FaceSrc::NextTask, d, b, sizeof b); set_text(el.o[0], b); break;
      case FaceEl::Weather: { face_src_text(FaceSrc::Weather, d, b2, sizeof b2); if (d.weatherFresh) { if (e.size <= 3) snprintf(b, sizeof b, "%s %s", b2, d.cond); else snprintf(b, sizeof b, "%d C %s", d.tempC, d.cond); } else snprintf(b, sizeof b, "--");
        set_text(el.o[0], b); set_fg(el.o[0], d.weatherFresh ? C(e.color) : C(0x636366)); break; }
      case FaceEl::Battery: {
        face_src_text(FaceSrc::Battery, d, b, sizeof b); set_text(el.o[1], b);
        if (el.o[0]) set_recolor(el.o[0], C(dot_color(face_src_dot(FaceSrc::Battery, d))));
        else if (el.o[2]) set_text(el.o[2], d.charging ? UX_I_BOLT : d.battery > 80 ? UX_I_BATT_FULL : d.battery > 55 ? UX_I_BATT_3Q : d.battery > 30 ? UX_I_BATT_HALF : d.battery > 12 ? UX_I_BATT_1Q : UX_I_BATT_EMPTY);
        break; }
      case FaceEl::Link: { if (el.o[0]) set_recolor(el.o[0], C(dot_color(face_src_dot(FaceSrc::Link, d))));
        if (el.o[1]) set_text(el.o[1], face_link_text(d.link));
        break; }
      case FaceEl::Hands: break;                                              // driven by hands_timer (continuous sweep)
      case FaceEl::DateWindow: if (c.valid) { set_text(el.o[0], DAYS[c.weekday % 7]); snprintf(b, sizeof b, "%d", c.day); set_text(el.o[1], b); } break;
      case FaceEl::Circle: if (e.badge != FaceSrc::None) { int n = face_src_count(e.badge, d); if (n != el.lastBadge) { el.lastBadge = n; badge_set(el.o[2], n); } }
        if (e.dot != FaceSrc::None) set_bg(el.o[3], C(dot_color(face_src_dot(e.dot, d))));
        break;
      case FaceEl::Card: face_src_text(e.value, d, b, sizeof b); set_text(el.o[1], b);
        if (e.labelsrc != FaceSrc::None) { face_src_text(e.labelsrc, d, b, sizeof b); set_text(el.o[2], b); }
        if (e.badge != FaceSrc::None) { int n = face_src_count(e.badge, d); if (n != el.lastBadge) { el.lastBadge = n; badge_set(el.o[3], n); } } break;
      case FaceEl::Pill: face_src_text(e.value, d, b, sizeof b); set_text(el.o[1], b);
        if (e.badge != FaceSrc::None) { int n = face_src_count(e.badge, d); if (n != el.lastBadge) { el.lastBadge = n; badge_set(el.o[2], n); } } break;
      case FaceEl::Chip: if (i == f->liveIdx) update_live(f); else { face_src_text(e.value, d, b, sizeof b); set_text(el.o[2], b); } break;
      case FaceEl::RowNext: { face_src_text(FaceSrc::NextTime, d, b2, sizeof b2); snprintf(b, sizeof b, b2[0] ? "NEXT  %s" : "NEXT", b2); set_text(el.o[1], b);
        face_src_text(FaceSrc::NextTask, d, b, sizeof b); set_text(el.o[2], b); set_fg(el.o[2], d.unlocked && d.haveNext ? lv_color_white() : C(0x636366)); break; }
      case FaceEl::RowNote: { face_src_text(FaceSrc::LastNote, d, b, sizeof b); set_text(el.o[1], b);
        if (d.haveNote) { if (d.lastNoteAgeMin < 1) snprintf(b, sizeof b, "now"); else if (d.lastNoteAgeMin < 60) snprintf(b, sizeof b, "%dm", d.lastNoteAgeMin); else snprintf(b, sizeof b, "%dh", d.lastNoteAgeMin / 60); } else b[0] = 0;
        set_text(el.o[2], b); break; }
      case FaceEl::Rings: for (int k = 0; k < e.nrings; k++) { int p = face_src_pct(e.ring[k].src, d); if (p < 0) p = 0; if (p != el.lastPct[k]) { el.lastPct[k] = p; lv_arc_set_value(el.o[k], p); } } break;
      default: break;
    }
  }
}

// ── widget pages ─────────────────────────────────────────────────────────────
void refresh_stopwatch(FaceUI* f) {
  if (!f->filled) return;
  Widget& w = f->w[W_STOPWATCH]; Stopwatch& s = os_stopwatch();
  auto fmt = [](char* o, size_t n, uint32_t ms) {
    const uint32_t m = ms / 60000;
    if (m >= 60) snprintf(o, n, "%u:%02u:%02u", (unsigned)(m / 60), (unsigned)(m % 60), (unsigned)(ms / 1000 % 60));
    else snprintf(o, n, "%02u:%02u.%02u", (unsigned)m, (unsigned)(ms / 1000 % 60), (unsigned)(ms / 10 % 100));
  };
  char b[40], t[24];
  fmt(b, sizeof b, s.elapsed(os_millis())); set_text(w.big, b);
  set_text(lv_obj_get_child(w.btnA, 0), s.running() ? "Pause" : "Start");
  set_text(lv_obj_get_child(w.btnB, 0), s.running() ? "Lap" : "Reset");
  for (int i = 0; i < 3; i++) {
    const int lap = s.laps() - 1 - i;
    if (lap >= 0) { fmt(t, sizeof t, s.lapAt(lap)); snprintf(b, sizeof b, "Lap %d   %s", s.lapNumber(lap), t); } else b[0] = 0;
    set_text(w.line[i], b);
  }
}
void refresh_list(Widget& w, const OsGlanceRow* rows, int n, int total, const char* empty, bool synced, bool live) {
  for (int i = 0; i < ROWS; i++) {
    const char* t = i < n ? rows[i].title : "";
    if (!synced) t = i == 1 ? "Not synced yet" : i == 2 ? "Connect to the Ventuno" : "";
    else if (!n && i == 1) t = empty;
    const bool message = !synced || !n;
    set_text(w.rowT[i], t); set_text(w.rowW[i], synced && i < n ? rows[i].when : "");
    lv_point_t ws = {0, 0};                                        // the title gets whatever the time does not need
    if (!message && rows[i].when[0]) { lv_text_get_size(&ws, rows[i].when, UX_F_CAPTION, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE); ws.x += 10; }
    lv_obj_set_width(w.rowT[i], UX_W - 80 - ws.x);
    lv_obj_set_style_text_align(w.rowT[i], message ? LV_TEXT_ALIGN_CENTER : LV_TEXT_ALIGN_LEFT, 0);
  }
  char b[40] = "";
  if (synced && total > n) snprintf(b, sizeof b, "+%d more", total - n);
  else if (taskMirror.everSynced() && !live) os_strlcpy(b, sizeof b, "From the last sync");
  set_text(w.foot, b);
}
void refresh_widgets(FaceUI* f) {
  if (!f->filled) return;
  OsWidgets w = widgetStore.get(); char b[96];
  const bool synced = taskMirror.hasData();
  const OsLinkState ls = ventunoLink.state();
  const bool live = ls == OsLinkState::Idle || ls == OsLinkState::Uploading || ls == OsLinkState::Syncing;

  Widget& wx = f->w[W_WEATHER];
  const OsWeatherState st = widgetStore.weatherState(os_time_local_seconds());
  if (st == OsWeatherState::Fresh) {
    snprintf(b, sizeof b, "%d C", (int)lroundf(w.weather.tempC)); set_text(wx.big, b); set_fg(wx.big, ux_pal.text);
    set_text(wx.line[0], w.weather.condition); set_text(wx.line[1], w.weather.city);
    snprintf(b, sizeof b, "Humidity %d%%  Wind %d km/h", w.weather.humidity, w.weather.windKmh); set_text(wx.line[2], b);
  } else {
    set_text(wx.big, "--"); set_fg(wx.big, ux_pal.text3);
    set_text(wx.line[0], st == OsWeatherState::Stale ? "Out of date" : "No weather yet");
    set_text(wx.line[1], st == OsWeatherState::Stale ? w.weather.city : "");
    set_text(wx.line[2], "Waiting for the board");
  }
  refresh_stopwatch(f);
  OS_PSRAM_BSS static OsGlanceRow rows[ROWS];
  int total = 0, n = os_today_tasks(rows, ROWS, &total);
  refresh_list(f->w[W_TASKS], rows, n, total, "No tasks for today", synced, live);
  n = os_reminders(rows, ROWS, false, &total);
  refresh_list(f->w[W_REMIND], rows, n, total, "No reminders", synced, live);
}

// ── visibility / timers ──────────────────────────────────────────────────────
bool page_shown(FaceUI* f) { return !lv_obj_has_flag(f->page, LV_OBJ_FLAG_HIDDEN); }
bool face_pane(FaceUI* f) { return lv_obj_get_scroll_x(f->pager) < UX_W; }        // any part of the dial on screen
bool widget_pane(FaceUI* f) { return lv_obj_get_scroll_x(f->pager) > 0; }
bool stopwatch_pane(FaceUI* f) { const int x = lv_obj_get_scroll_x(f->pager); return x > UX_W * W_STOPWATCH && x < UX_W * (W_STOPWATCH + 2); }

void fill_widgets(FaceUI* f);
// The cards live in internal heap, which BLE and vault saves need: build on first swipe, free when covered.
void drop_widgets(FaceUI* f) {
  if (!f->filled) return;
  for (int i = 0; i < W_COUNT; i++) lv_obj_clean(f->wpg[i]);
  f->filled = false;
}
// The stopwatch digits run only while that page is on screen and counting.
void apply_stopwatch(FaceUI* f) {
  if (!f->swTimer) return;
  if (page_shown(f) && f->filled && stopwatch_pane(f) && os_stopwatch().running() && !os_sheet_is_open()) lv_timer_resume(f->swTimer);
  else lv_timer_pause(f->swTimer);
}
void sw_cb(lv_timer_t* t) { if (os_face_visible()) refresh_stopwatch((FaceUI*)lv_timer_get_user_data(t)); }
void refresh_visible(FaceUI* f) {
  if (face_pane(f) && !os_sheet_is_open()) refresh_face(f);
  if (widget_pane(f)) { fill_widgets(f); refresh_widgets(f); }
  apply_stopwatch(f);
}
void apply_timers(FaceUI* f) {
  if (!f->tick) return;
  if (!page_shown(f)) {
    lv_timer_pause(f->tick); if (f->handTimer) lv_timer_pause(f->handTimer); if (f->liveTimer) lv_timer_pause(f->liveTimer);
    drop_widgets(f); apply_stopwatch(f); return;
  }
  if (lv_timer_get_paused(f->tick)) { lv_timer_resume(f->tick); f->lastRun = lv_tick_get(); refresh_visible(f); }
  if (f->handTimer) { if (face_pane(f) && !os_sheet_is_open()) lv_timer_resume(f->handTimer); else lv_timer_pause(f->handTimer); }
  if (f->liveTimer && (!face_pane(f) || os_sheet_is_open())) lv_timer_pause(f->liveTimer);
  apply_stopwatch(f);
}
// 1 Hz while the face is up. While the panel is dark / AOD it only polls for the wake (no data reads, no drawing).
void tick_cb(lv_timer_t* t) {
  FaceUI* f = (FaceUI*)lv_timer_get_user_data(t);
  uint32_t now = lv_tick_get(), gap = now - f->lastRun; f->lastRun = now;
  if (!os_face_visible()) {
    if (!f->dark) { f->dark = true; lv_timer_set_period(f->tick, 250); if (f->liveTimer) lv_timer_pause(f->liveTimer); if (f->swTimer) lv_timer_pause(f->swTimer); }
    return;
  }
  if (f->dark || gap > 3000) {                       // woke up (the LVGL timers stop entirely with the panel off)
    f->dark = false; lv_timer_set_period(f->tick, 1000);
    os_sheet_close();
    lv_obj_scroll_to_x(f->pager, 0, LV_ANIM_OFF);    // a watch wakes to its face
    drop_widgets(f);
    apply_timers(f);
  }
  refresh_visible(f);
}
void ev_cb(const OsEvent&, void* owner) {
  FaceUI* f = (FaceUI*)owner;
  if (page_shown(f) && os_face_visible()) refresh_visible(f);
}
void vis_cb(lv_event_t* e) {
  FaceUI* f = (FaceUI*)lv_event_get_user_data(e);
  if (!page_shown(f)) os_sheet_close();              // the PIN pad or an app took over
  apply_timers(f);
}
void sheet_changed(void*) {
  if (!g_face) return;
  apply_timers(g_face);
  if (!os_sheet_is_open() && page_shown(g_face) && os_face_visible()) refresh_visible(g_face);
}
void pager_cb(lv_event_t* e) {
  FaceUI* f = (FaceUI*)lv_event_get_user_data(e);
  lv_event_code_t code = lv_event_get_code(e);
  if (code == LV_EVENT_SCROLL_BEGIN) { fill_widgets(f); refresh_widgets(f); refresh_face(f); }   // both panes are current before they slide in
  else if (code == LV_EVENT_SCROLL || code == LV_EVENT_SCROLL_END) apply_timers(f);
}
// Unlock gesture: double-tap on the background (complications and widget cards keep their single tap).
void tap_cb(lv_event_t* e) {
  FaceUI* f = (FaceUI*)lv_event_get_user_data(e);
  lv_indev_t* in = lv_indev_active(); if (!in) return;
  lv_point_t p; lv_indev_get_point(in, &p);
  lv_event_code_t code = lv_event_get_code(e);
  if (code == LV_EVENT_PRESSED) { f->downPt = p; return; }
  if (code != LV_EVENT_SHORT_CLICKED) return;
  if (LV_ABS(p.x - f->downPt.x) > 20 || LV_ABS(p.y - f->downPt.y) > 20) { f->tapArmed = false; return; }   // that was a swipe
  uint32_t now = lv_tick_get();
  if (f->tapArmed && now - f->tapAt <= 450 && LV_ABS(p.x - f->tapPt.x) <= 60 && LV_ABS(p.y - f->tapPt.y) <= 60) {
    f->tapArmed = false;
    if (ux_nav_busy()) return;
    if (osSecurity.unlocked()) os_open_launcher(); else os_begin_unlock();
    return;
  }
  f->tapArmed = true; f->tapAt = now; f->tapPt = p;
}
void del_cb(lv_event_t* e) {
  FaceUI* f = (FaceUI*)lv_event_get_user_data(e);
  if (f->tick) lv_timer_delete(f->tick);
  if (f->handTimer) lv_timer_delete(f->handTimer);
  if (f->liveTimer) lv_timer_delete(f->liveTimer);
  if (f->swTimer) lv_timer_delete(f->swTimer);
  f->tick = f->handTimer = f->liveTimer = f->swTimer = nullptr;
  os_events_unsubscribe_owner(f);                    // per instance: a new face exists before the old one is deleted
  if (g_face == f) g_face = nullptr;
  delete f;
}

// Page dots, drawn (not objects): dot `idx` of W_COUNT + 1 pages lit.
void dots_draw(lv_event_t* e) {
  lv_layer_t* layer = lv_event_get_layer(e); lv_obj_t* o = (lv_obj_t*)lv_event_get_target(e);
  int idx = (int)(intptr_t)lv_event_get_user_data(e);
  lv_area_t a; lv_obj_get_coords(o, &a);
  int x = (a.x1 + a.x2) / 2 - (W_COUNT + 1) * 16 / 2;
  for (int i = 0; i <= W_COUNT; i++, x += 16) {
    lv_draw_rect_dsc_t d; lv_draw_rect_dsc_init(&d);
    d.radius = LV_RADIUS_CIRCLE; d.bg_color = i == idx ? ux_pal.text : ux_pal.text3; d.bg_opa = LV_OPA_COVER;
    lv_area_t r = {x + 4, a.y2 - 24, x + 11, a.y2 - 17};
    lv_draw_rect(layer, &d, &r);
  }
}
void widget_tap(void* ctx) { if (!ux_nav_busy()) os_face_open_app((const char*)ctx); }
void sw_start(void*) {
  if (!g_face) return;
  Stopwatch& s = os_stopwatch(); const uint32_t now = os_millis(); os_haptic(OsHaptic::Click);
  if (s.running()) s.stop(now); else s.start(now);
  refresh_stopwatch(g_face); apply_stopwatch(g_face);
}
void sw_lap(void*) {
  if (!g_face) return;
  Stopwatch& s = os_stopwatch(); os_haptic(OsHaptic::Tick);
  if (s.running()) s.lap(os_millis()); else s.reset();
  refresh_stopwatch(g_face);
}

void fill_widgets(FaceUI* f) {
  if (f->filled) return;
  static const char* const TITLE[W_COUNT] = {"Weather", "Stopwatch", "Tasks", "Reminders"};
  static const char* const APP[W_COUNT]   = {nullptr, nullptr, "tasks", "tasks"};
  for (int i = 0; i < W_COUNT; i++) {
    Widget& w = f->w[i]; w = Widget{};
    lv_obj_t* card = ux_plain(f->wpg[i], 24, 56, UX_W - 48, 390);
    lv_obj_set_style_bg_color(card, ux_pal.surface, 0); lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0); lv_obj_set_style_radius(card, 30, 0);
    if (APP[i]) ux_tappable(card, widget_tap, (void*)APP[i]);
    else lv_obj_add_flag(card, (lv_obj_flag_t)(LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_EVENT_BUBBLE));   // double-tap works on it too
    auto text = [&](const lv_font_t* font, lv_color_t col, int y) {
      lv_obj_t* l = ux_label(card, "", font, col);
      lv_obj_set_pos(l, 16, y); lv_obj_set_size(l, UX_W - 80, lv_font_get_line_height(font));
      lv_label_set_long_mode(l, LV_LABEL_LONG_DOT); lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
      return l;
    };
    auto button = [&](int x, int y, int bw, int bh, const char* label, UxTapFn fn, void* ctx) {
      lv_obj_t* b = ux_card(card, bw, bh); lv_obj_set_pos(b, x, y); lv_obj_set_style_radius(b, bh / 2, 0);
      lv_obj_set_style_bg_color(b, ux_pal.surface2, 0);
      lv_obj_center(ux_label(b, label, UX_F_BODY_B, ux_pal.text)); ux_tappable(b, fn, ctx); return b;
    };
    w.title = text(UX_F_SMALL, ux_pal.text2, 24); set_text(w.title, TITLE[i]);
    if (i == W_WEATHER) {
      w.big = text(UX_F_BIG, ux_pal.text, 92);
      for (int k = 0; k < 3; k++) w.line[k] = text(k == 0 ? UX_F_BODY_B : UX_F_SMALL, k == 0 ? ux_pal.text : ux_pal.text2, 200 + k * 46);
    } else if (i == W_STOPWATCH) {
      w.big = text(UX_F_BIG, ux_pal.text, 70);
      w.btnA = button(20, 142, 152, 64, "Start", sw_start, nullptr);
      w.btnB = button(190, 142, 152, 64, "Reset", sw_lap, nullptr);
      for (int k = 0; k < 3; k++) w.line[k] = text(UX_F_SMALL, ux_pal.text2, 222 + k * 32);
      button(111, 326, 140, 48, "Timer", widget_tap, (void*)"clock-timer");
    } else {
      for (int k = 0; k < ROWS; k++) {
        w.rowT[k] = text(UX_F_BODY_B, ux_pal.text, 72 + k * 52);
        w.rowW[k] = text(UX_F_CAPTION, ux_pal.text2, 78 + k * 52);
        lv_obj_set_x(w.rowW[k], UX_W - 48 - 16 - 130); lv_obj_set_width(w.rowW[k], 130); lv_obj_set_style_text_align(w.rowW[k], LV_TEXT_ALIGN_RIGHT, 0);
      }
      w.foot = text(UX_F_CAPTION, ux_pal.text3, 350);
    }
  }
  f->filled = true;
}
// Empty pages (they give the pager its width and draw the page dots).
void build_widget_pages(FaceUI* f) {
  for (int i = 0; i < W_COUNT; i++) {
    f->wpg[i] = ux_plain(f->pager, UX_W * (i + 1), 0, UX_W, UX_H);
    lv_obj_add_event_cb(f->wpg[i], dots_draw, LV_EVENT_DRAW_MAIN, (void*)(intptr_t)(i + 1));
  }
}

FaceDef load_def() {
  uint32_t sel = os_kv_get_u32("os", "face", 0);
  if (sel == 100) {
    char name[24] = {0}; os_kv_get("os", "facepk", name, sizeof name - 1);
    char rel[96]; snprintf(rel, sizeof rel, "@sd/FACES/%s/face.json", name);
    static char* buf = (char*)os_alloc_bulk(FACE_MAX_JSON + 1); int n = buf ? os_fs_read(rel, buf, FACE_MAX_JSON) : -1;
    FaceDef* d = new FaceDef(); char why[32];
    if (n > 0 && face_parse(buf, (size_t)n, d, why, sizeof why)) { FaceDef r = *d; delete d; return r; }
    delete d; os_logf("[face] pack '%s' rejected (%s), using built-in", name, n > 0 ? why : "unreadable");
  }
  return face_builtin((int)(sel < (uint32_t)face_builtin_count() ? sel : 0));
}

// ── build one element ─────────────────────────────────────────────────────────
void build_element(FaceUI* f, int i, lv_obj_t* fp, uint32_t bg) {
  const FaceElement& e = f->def.el[i]; El& el = f->el[i];
  const lv_font_t* font = fsz(e.size);
  auto place_text = [&](lv_obj_t* o, int h) {
    lv_obj_set_width(o, UX_W);
    int x = e.align == FaceAlign::Left ? e.x : e.align == FaceAlign::Right ? e.x - UX_W : e.x - UX_W / 2;
    lv_obj_set_pos(o, x, e.y - h / 2);
    lv_obj_set_style_text_align(o, e.align == FaceAlign::Left ? LV_TEXT_ALIGN_LEFT : e.align == FaceAlign::Right ? LV_TEXT_ALIGN_RIGHT : LV_TEXT_ALIGN_CENTER, 0);
  };
  auto icon_sz = [&](int dflt) { return e.isz ? (int)e.isz : dflt; };
  switch (e.kind) {
    case FaceEl::Time: {
      int h = lv_font_get_line_height(font);
      lv_obj_t* row = ux_plain(fp, 0, 0, UX_W, h + 4); place_text(row, h + 4);
      lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
      lv_obj_set_flex_align(row, e.align == FaceAlign::Left ? LV_FLEX_ALIGN_START : e.align == FaceAlign::Right ? LV_FLEX_ALIGN_END : LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER);
      lv_obj_set_style_pad_column(row, 6, 0);
      el.o[0] = ux_label(row, "00:00", font, C(e.color)); el.o[1] = ux_label(row, "", UX_F_SMALL, ux_pal.text2); break; }
    case FaceEl::Date: case FaceEl::Seconds: case FaceEl::NextTask: case FaceEl::Weather: case FaceEl::Label:
      el.o[0] = ux_label(fp, e.kind == FaceEl::Label ? e.text : "", font, C(e.color)); place_text(el.o[0], lv_font_get_line_height(font));
      lv_label_set_long_mode(el.o[0], LV_LABEL_LONG_DOT); lv_obj_set_height(el.o[0], lv_font_get_line_height(font)); break;
    case FaceEl::Battery: {
      lv_obj_t* row = ux_plain(fp, e.x, e.y, 120, 36); lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW); lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER); lv_obj_set_style_pad_column(row, 8, 0);
      if (e.icon[0]) { el.o[0] = os_icon_obj(row, e.icon, icon_sz(32), C(0x34C759)); el.o[1] = ux_label(row, "--", font, C(e.color)); }
      else { el.o[2] = ux_icon(row, UX_I_BATT_FULL, UX_ICON_S, C(e.color)); el.o[0] = nullptr; el.o[1] = ux_label(row, "--", font, C(e.color)); }
      break; }
    case FaceEl::Link: {
      lv_obj_t* row = ux_plain(fp, e.x, e.y, 200, 36); lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW); lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER); lv_obj_set_style_pad_column(row, 8, 0);
      el.o[0] = os_icon_obj(row, e.icon[0] ? e.icon : "bt", icon_sz(28), C(0x636366));
      if (e.value == FaceSrc::Link) el.o[1] = ux_label(row, "", UX_F_CAPTION, ux_pal.text2);
      make_tappable(f, i, row); break; }
    case FaceEl::Ticks: {
      int R = e.radius; lv_obj_t* o = ux_plain(fp, e.x - R, e.y - R, R * 2, R * 2);
      TickSpec* ts = new TickSpec{R, e.color, e.color2};
      lv_obj_add_event_cb(o, ticks_draw, LV_EVENT_DRAW_MAIN, ts); lv_obj_add_event_cb(o, ticks_del, LV_EVENT_DELETE, ts); el.o[0] = o; break; }
    case FaceEl::Numerals:
      for (int n = 1; n <= 12; n++) {
        float a = n * 30 * 3.14159265f / 180.0f; char t[4]; snprintf(t, sizeof t, "%d", n);
        lv_obj_t* l = ux_label(fp, t, font, C(e.color)); lv_obj_update_layout(l);
        lv_obj_set_pos(l, (int)(e.x + sinf(a) * e.radius - lv_obj_get_width(l) / 2), (int)(e.y - cosf(a) * e.radius - lv_obj_get_height(l) / 2));
      } break;
    case FaceEl::Hands: {
      f->handsIdx = i; static const int W[3] = {13, 9, 3};
      for (int k = 0; k < 3; k++) {
        lv_obj_t* ln = lv_line_create(fp); lv_obj_remove_flag(ln, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_style_line_width(ln, W[k], 0); lv_obj_set_style_line_rounded(ln, true, 0); lv_obj_set_style_line_color(ln, C(k == 2 ? e.color2 : e.color), 0); el.o[k] = ln;
      }
      lv_obj_t* pin = box(fp, e.x - 8, e.y - 8, 16, 16, 8, e.color2); el.o[3] = pin;
      lv_obj_t* hole = box(fp, e.x - 3, e.y - 3, 6, 6, 3, bg); el.o[4] = hole; break; }
    case FaceEl::DateWindow: {
      lv_obj_t* c = ux_plain(fp, e.x, e.y, 100, 44);
      el.o[0] = lbl(c, "WED", UX_F_CAPTION, e.color, 0, 12); el.o[1] = lbl(c, "9", UX_F_HEAD, e.color2, 50, 4); break; }
    case FaceEl::Circle: {
      int d = e.w; lv_obj_t* c = box(fp, e.x, e.y, d, d, LV_RADIUS_CIRCLE, e.color);
      lv_obj_t* ic = os_icon_obj(c, e.icon, icon_sz(42), lv_color_white()); lv_obj_center(ic);
      el.o[0] = c; el.o[1] = ic;
      if (e.badge != FaceSrc::None) { el.o[2] = badge(c, d - 26, -10, bg); lv_obj_add_flag(el.o[2], LV_OBJ_FLAG_HIDDEN); }
      if (e.dot != FaceSrc::None) { el.o[3] = box(c, d - 22, d - 22, 20, 20, 10, 0x636366); lv_obj_set_style_border_width(el.o[3], 3, 0); lv_obj_set_style_border_color(el.o[3], C(bg), 0); }
      make_tappable(f, i, c); break; }
    case FaceEl::Card: {
      lv_obj_t* c = box(fp, e.x, e.y, e.w, e.h, 28, CARD); el.o[0] = c;
      lv_obj_t* ib = box(c, 14, 14, 44, 44, 22, e.color); lv_obj_t* ic = os_icon_obj(ib, e.icon[0] ? e.icon : "tasks", icon_sz(26), lv_color_white()); lv_obj_center(ic);
      el.o[1] = lbl_fit(c, "--", UX_F_HEAD, 0xFFFFFF, 14, e.h - 62, e.w - 20);
      el.o[2] = lbl_fit(c, e.label, UX_F_CAPTION, GREY, 14, e.h - 28, e.w - 20);
      if (e.badge != FaceSrc::None) { el.o[3] = badge(c, e.w - 40, 6, CARD); lv_obj_add_flag(el.o[3], LV_OBJ_FLAG_HIDDEN); }
      make_tappable(f, i, c); break; }
    case FaceEl::Pill: {
      lv_obj_t* c = box(fp, e.x, e.y, e.w, e.h, e.h / 2, CARD); el.o[0] = c; int is = icon_sz(32);
      lv_obj_t* ic = os_icon_obj(c, e.icon[0] ? e.icon : "tasks", is, C(e.color)); lv_obj_set_pos(ic, 12, (e.h - is) / 2);
      el.o[1] = lbl_fit(c, "--", UX_F_SMALL, 0xFFFFFF, 12 + is + 4, (e.h - lv_font_get_line_height(UX_F_SMALL)) / 2, e.w - (12 + is + 4) - 4);   // "08:30" at 24 px needs ~66 px
      if (e.badge != FaceSrc::None) { el.o[2] = badge(c, e.w - 40, -10, bg); lv_obj_add_flag(el.o[2], LV_OBJ_FLAG_HIDDEN); }
      make_tappable(f, i, c); break; }
    case FaceEl::Chip: if (e.value == FaceSrc::Timer && f->liveIdx < 0) {      // the live row
      f->liveIdx = i;
      lv_obj_t* row = ux_plain(fp, e.x, e.y, e.w, e.h); el.o[0] = row;
      for (int k = 0; k < 2; k++) {
        lv_obj_t* s = box(row, 0, 0, e.w, e.h, e.h / 2, e.color2); el.o[1 + k] = s;
        el.o[6 + k] = ux_plain(s, 0, 0, e.isz ? e.isz : 30, e.isz ? e.isz : 30);
        el.o[3 + k] = lbl(s, "", UX_F_SMALL, 0xFFFFFF, 0, 0); lv_label_set_long_mode(el.o[3 + k], LV_LABEL_LONG_DOT);
        lv_obj_add_flag(s, LV_OBJ_FLAG_CLICKABLE); ux_tappable(s, live_tap, (void*)(intptr_t)k);
      }
      el.o[5] = lbl(el.o[1], "", UX_F_CAPTION, GREY, 0, 0);
      lv_obj_add_flag(el.o[2], LV_OBJ_FLAG_HIDDEN);
      break; } else {
      lv_obj_t* c = box(fp, e.x, e.y, e.w, e.h, e.h / 2, e.color2); el.o[0] = c; int is = icon_sz(30);
      lv_obj_t* ic = os_icon_obj(c, e.icon[0] ? e.icon : "timer", is, C(e.color)); lv_obj_set_pos(ic, 14, (e.h - is) / 2);
      int lh = lv_font_get_line_height(UX_F_CAPTION), vh = lv_font_get_line_height(UX_F_SMALL);
      el.o[1] = lbl(c, e.label[0] ? e.label : "SET", UX_F_CAPTION, e.color, 14 + is + 8, (e.h - lh) / 2);
      el.o[2] = lbl(c, "5:00", UX_F_SMALL, 0xFFFFFF, 14 + is + 8 + 52, (e.h - vh) / 2);
      make_tappable(f, i, c); break; }
    case FaceEl::RowNext: {
      lv_obj_t* c = box(fp, e.x, e.y, e.w, e.h, 28, CARD); el.o[0] = c;
      box(c, 16, 20, 6, e.h > 40 ? e.h - 40 : 0, 3, e.color);
      el.o[1] = lbl_fit(c, "NEXT", UX_F_CAPTION, e.color, 38, 14, e.w - 60); el.o[2] = lbl_fit(c, "", UX_F_BODY_B, 0xFFFFFF, 38, e.h - 14 - lv_font_get_line_height(UX_F_BODY_B), e.w - 60);
      make_tappable(f, i, c); break; }
    case FaceEl::RowNote: {
      lv_obj_t* c = box(fp, e.x, e.y, e.w, e.h, e.h / 2, e.color2); el.o[0] = c; int is = icon_sz(30);
      lv_obj_set_style_border_width(c, 2, 0); lv_obj_set_style_border_color(c, C(e.color), 0);
      lv_obj_t* ic = os_icon_obj(c, e.icon[0] ? e.icon : "mic", is, C(e.color)); lv_obj_set_pos(ic, 18, (e.h - is) / 2);
      el.o[1] = lbl_fit(c, "", UX_F_SMALL, 0xFFFFFF, 60, (e.h - lv_font_get_line_height(UX_F_SMALL)) / 2, e.w - 60 - 64);
      el.o[2] = lbl(c, "", UX_F_CAPTION, GREY, e.w - 56, (e.h - lv_font_get_line_height(UX_F_CAPTION)) / 2);
      make_tappable(f, i, c); break; }
    case FaceEl::Rings: {
      for (int k = 0; k < e.nrings; k++) {
        int r = e.radius - k * (e.w + 4), dia = 2 * r + e.w;
        lv_obj_t* a = lv_arc_create(fp); lv_obj_set_size(a, dia, dia); lv_obj_set_pos(a, e.x - dia / 2, e.y - dia / 2);
        lv_arc_set_rotation(a, 270); lv_arc_set_bg_angles(a, 0, 360); lv_arc_set_range(a, 0, 100); lv_arc_set_value(a, 0);
        lv_obj_remove_style(a, nullptr, LV_PART_KNOB); lv_obj_remove_flag(a, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_style_arc_width(a, e.w, LV_PART_MAIN); lv_obj_set_style_arc_width(a, e.w, LV_PART_INDICATOR);
        lv_obj_set_style_arc_color(a, C(dim(e.ring[k].color, 18)), LV_PART_MAIN); lv_obj_set_style_arc_color(a, C(e.ring[k].color), LV_PART_INDICATOR);
        lv_obj_set_style_arc_rounded(a, true, LV_PART_MAIN); lv_obj_set_style_arc_rounded(a, true, LV_PART_INDICATOR);
        el.o[k] = a;
      } break; }
  }
}
void show_stopwatch_page() {
  FaceUI* f = g_face;
  fill_widgets(f);
  lv_obj_scroll_to_x(f->pager, UX_W * (W_STOPWATCH + 1), LV_ANIM_OFF);
  refresh_widgets(f); apply_timers(f);
}
}   // namespace

// ── public ────────────────────────────────────────────────────────────────────
void os_face_set_shift(int dx, int dy) {
  g_shiftX = dx; g_shiftY = dy;
  if (g_face) { lv_obj_set_style_translate_x(g_face->fp, dx, 0); lv_obj_set_style_translate_y(g_face->fp, dy, 0); }
}
bool os_face_dial_showing() {
  if (!g_face || g_face->handsIdx < 0 || !os_on_face() || os_sheet_is_open()) return false;
  const int sx = lv_obj_get_scroll_x(g_face->pager);
  return sx > -8 && sx < 8;                                         // not swiped to a widget page
}
int os_face_selected() { return (int)os_kv_get_u32("os", "face", 0); }
void os_face_select(int idx) { os_kv_set_u32("os", "face", (uint32_t)(idx < 0 ? 0 : idx)); }
bool os_face_pack_use(const char* name) {
  if (!name || strlen(name) >= 24) return false;
  os_kv_set("os", "facepk", name, strlen(name)); os_kv_set_u32("os", "face", 100); return true;
}
int os_face_pack_scan(char names[][24], int cap) {
  char dir[160]; if (!os_fs_path(dir, sizeof dir, "@sd/FACES")) return 0;
  DIR* d = opendir(dir); if (!d) return 0;
  int n = 0; struct dirent* e;
  while ((e = readdir(d)) && n < cap) {
    if (e->d_name[0] == '.' || strlen(e->d_name) >= 24) continue;
    char rel[96]; snprintf(rel, sizeof rel, "@sd/FACES/%s/face.json", e->d_name);
    static char* buf = (char*)os_alloc_bulk(FACE_MAX_JSON + 1); int len = buf ? os_fs_read(rel, buf, FACE_MAX_JSON) : -1;
    FaceDef* f = new FaceDef(); char why[32]; bool ok = len > 0 && face_parse(buf, (size_t)len, f, why, sizeof why); delete f;
    if (ok) strcpy(names[n++], e->d_name);                     // invalid packs are simply not offered
  }
  closedir(d); return n;
}
void os_face_open_app(const char* id) { os_open_after_unlock(id); }   // a locked watch asks for the PIN, then opens `id`

// The AOD is about to fade out (os_aod): bring the face up to date NOW, before the first frame is drawn.
void os_face_wake() {
  FaceUI* f = g_face;
  if (!f || !f->tick || !page_shown(f)) return;
  os_sheet_close();
  f->dark = false; f->lastRun = lv_tick_get(); lv_timer_set_period(f->tick, 1000);
  lv_obj_scroll_to_x(f->pager, 0, LV_ANIM_OFF);
  drop_widgets(f);
  apply_timers(f);
  refresh_face(f);
  if (f->handTimer) { f->asleep = true; hands_timer(f->handTimer); lv_timer_reset(f->handTimer); }
}

lv_obj_t* os_face_page() {
  FaceUI* f = new FaceUI(); f->def = load_def(); g_face = f;
  lv_obj_t* page = ux_nav_new_page(); f->page = page;
  lv_obj_set_style_bg_color(page, C(f->def.bg), 0);
  f->pager = ux_plain(page, 0, 0, UX_W, UX_H);
  lv_obj_add_flag(f->pager, (lv_obj_flag_t)(LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE));
  lv_obj_set_scroll_dir(f->pager, LV_DIR_HOR); lv_obj_set_scroll_snap_x(f->pager, LV_SCROLL_SNAP_START);
  lv_obj_set_scrollbar_mode(f->pager, LV_SCROLLBAR_MODE_OFF); lv_obj_add_flag(f->pager, LV_OBJ_FLAG_SCROLL_ONE);
  lv_obj_t* fp = ux_plain(f->pager, 0, 0, UX_W, UX_H); f->fp = fp;
  lv_obj_add_flag(fp, LV_OBJ_FLAG_OVERFLOW_VISIBLE);
  for (int i = 0; i < f->def.count; i++) build_element(f, i, fp, f->def.bg);
  if (f->handsIdx >= 0)                             // hands + pin on top, once (reordering each second repainted the whole face)
    for (int k = 0; k < 5; k++) lv_obj_move_foreground(f->el[f->handsIdx].o[k]);
  build_widget_pages(f);

  os_face_set_shift(g_shiftX, g_shiftY);
  os_sheet_on_change(sheet_changed, nullptr);
  if (f->liveIdx >= 0) { f->liveTimer = lv_timer_create(live_cb, 1000, f); lv_timer_pause(f->liveTimer); }
  f->swTimer = lv_timer_create(sw_cb, 50, f); lv_timer_pause(f->swTimer);
  refresh_face(f);
  f->lastRun = lv_tick_get();
  f->tick = lv_timer_create(tick_cb, 1000, f);
  if (f->handsIdx >= 0) { f->handTimer = lv_timer_create(hands_timer, 60, f); hands_timer(f->handTimer); }
  os_events_subscribe(ev_cb, f, os_ev_bit(OS_EV_WIDGETS_COMMIT) | os_ev_bit(OS_EV_SNAPSHOT_COMMIT) | os_ev_bit(OS_EV_LINK_STATE) | os_ev_bit(OS_EV_UNLOCKED) | os_ev_bit(OS_EV_LOCKED) |
                      os_ev_bit(OS_EV_SETTINGS_CHANGED) | os_ev_bit(OS_EV_MINUTE_TICK) | os_ev_bit(OS_EV_NOTIFY) | os_ev_bit(OS_EV_VOICE_SENT) | os_ev_bit(OS_EV_VOICE_STATE));
  lv_obj_add_event_cb(f->pager, pager_cb, LV_EVENT_ALL, f);
  lv_obj_add_event_cb(f->pager, tap_cb, LV_EVENT_ALL, f);
  lv_obj_add_event_cb(page, vis_cb, (lv_event_code_t)ux_nav_event_visibility(), f);
  lv_obj_add_event_cb(page, del_cb, LV_EVENT_DELETE, f);
  return page;
}

float os_face_probe_second_deg() { return os_face_probe_second_deg_impl(g_face); }   // test hook: last drawn second-hand angle
