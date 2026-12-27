#include "os/os_psram.h"
#include "os/face_sheets.h"
#include "os/shell.h"
#include "os/task_mirror.h"
#include "os/os_events.h"
#include "os/os_time.h"
#include "os/os_timers.h"
#include "os/os_port.h"
#include "os/os_util.h"
#include "os/os_hardware.h"
#include "ux_widgets.h"
#include <stdio.h>
#include <string.h>

// ── planner queries ───────────────────────────────────────────────────────────
namespace {
const char* MON[12] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};

// keep the `cap` smallest by sort key, in order (stable for equal keys)
void insert_row(OsGlanceRow* out, int cap, int& n, const OsGlanceRow& r) {
  int i = n;
  while (i > 0 && out[i - 1].sort > r.sort) i--;
  if (i >= cap) return;
  for (int k = (n < cap ? n : cap - 1); k > i; k--) out[k] = out[k - 1];
  out[i] = r; if (n < cap) n++;
}
struct Dismissed { int32_t id; int64_t at; };
Dismissed s_dismissed[8]; int s_nextDismiss = 0;
int32_t id_hash(const char* s) { uint32_t h = 2166136261u; while (*s) h = (h ^ (uint8_t)*s++) * 16777619u; return (int32_t)h; }
}

int os_today_tasks(OsGlanceRow* out, int cap, int* total) {
  int n = 0, all = 0;
  const int64_t now = os_time_local_seconds();
  char today[11] = "";
  if (now) { OsLocal l = os_local_from_seconds(now); snprintf(today, sizeof today, "%04d-%02d-%02d", l.year, l.month, l.day); }
  OsTask t;
  for (int i = 0; taskMirror.taskAt(i, &t); i++) {
    if (t.done || (today[0] && t.date[0] && strcmp(t.date, today) > 0)) continue;     // ISO dates compare as text
    OsGlanceRow r{}; os_strlcpy(r.title, sizeof r.title, t.title);
    const bool overdue = today[0] && t.date[0] && strcmp(t.date, today) < 0;
    int m = 0, d = 0, y = 0;
    if (overdue && sscanf(t.date, "%d-%d-%d", &y, &m, &d) == 3 && m >= 1 && m <= 12) snprintf(r.when, sizeof r.when, "%d %s", d, MON[m - 1]);
    else os_strlcpy(r.when, sizeof r.when, t.time);
    int mins = 0;                                                  // overdue first, then by time of day, untimed last
    r.sort = overdue ? -1 : os_parse_hhmm(t.time, &mins) ? mins : 24 * 60;
    all++; insert_row(out, cap, n, r);
  }
  if (total) *total = all;
  return n;
}

int os_reminders(OsGlanceRow* out, int cap, bool todayOnly, int* total) {
  int n = 0, all = 0;
  const int64_t now = os_time_local_seconds(), day = now / 86400;
  OsAlarmRec a;
  for (int i = 0; taskMirror.alarmAt(i, &a); i++) {
    if (!a.enabled || a.nextLocal <= 0) continue;
    if (now && (a.nextLocal / 86400 < day || (todayOnly && a.nextLocal / 86400 != day))) continue;
    OsGlanceRow r{}; os_strlcpy(r.title, sizeof r.title, a.label); r.sort = a.nextLocal;
    OsLocal l = os_local_from_seconds(a.nextLocal);
    if (!now || a.nextLocal / 86400 == day) os_strlcpy(r.when, sizeof r.when, a.time);
    else snprintf(r.when, sizeof r.when, "%d %s %s", l.day, MON[(l.month - 1) % 12], a.time);
    all++; insert_row(out, cap, n, r);
  }
  if (total) *total = all;
  return n;
}

bool os_due_soon(OsDue* out) {
  const int64_t now = os_time_local_seconds();
  if (!now) return false;
  bool found = false;
  OsAlarmRec a;
  for (int i = 0; taskMirror.alarmAt(i, &a); i++) {
    if (!a.enabled || a.nextLocal <= now || a.nextLocal - now > 600 || (found && a.nextLocal >= out->at)) continue;
    const int32_t id = id_hash(a.id);
    bool hidden = false; for (auto& d : s_dismissed) hidden |= d.id == id && d.at == a.nextLocal;
    if (hidden) continue;
    found = true; out->id = id; out->at = a.nextLocal; out->minutes = (int)((a.nextLocal - now + 59) / 60);
    os_strlcpy(out->label, sizeof out->label, a.label); os_strlcpy(out->time, sizeof out->time, a.time);
  }
  return found;
}
void os_due_dismiss(int32_t id, int64_t at) { s_dismissed[s_nextDismiss] = {id, at}; s_nextDismiss = (s_nextDismiss + 1) % 8; }

// ── sheets ────────────────────────────────────────────────────────────────────
namespace {
enum class Kind : uint8_t { None, Today, Quick, Control, Due, Ringing };
struct Sheet {
  lv_obj_t* root = nullptr; lv_obj_t* body = nullptr; lv_obj_t* big = nullptr; lv_obj_t* btnL = nullptr;
  lv_timer_t* timer = nullptr; Kind kind = Kind::None; OsDue due{};
};
Sheet* s = nullptr;
uint32_t s_pickMs = 5 * 60000;                     // the quick timer remembers the last length
void (*s_change)(void*) = nullptr; void* s_changeCtx = nullptr;
void changed() { if (s_change) s_change(s_changeCtx); }

// Runs for our own close and when the face page is deleted under the sheet (lock, face change).
void on_delete(lv_event_t* e) {
  Sheet* sh = (Sheet*)lv_event_get_user_data(e);
  if (sh->timer) lv_timer_delete(sh->timer);
  os_events_unsubscribe_owner(sh);
  if (s == sh) s = nullptr;
  delete sh;
}
void on_gesture(lv_event_t*) {
  lv_indev_t* in = lv_indev_active();
  if (!s || !in) return;
  const lv_dir_t d = lv_indev_get_gesture_dir(in);
  if (d == LV_DIR_LEFT || d == LV_DIR_RIGHT || (d == LV_DIR_BOTTOM && (!s->body || lv_obj_get_scroll_y(s->body) <= 0))) {
    lv_indev_wait_release(in); os_sheet_close();
  }
}
void close_tap(void*) { os_sheet_close(); }
void close_click(lv_event_t*) { os_sheet_close(); }

lv_obj_t* text(lv_obj_t* par, const char* t, const lv_font_t* f, lv_color_t c, int y) {
  lv_obj_t* l = ux_label(par, t, f, c);
  lv_obj_set_size(l, UX_W - 60, lv_font_get_line_height(f)); lv_obj_set_pos(l, 30, y);
  lv_label_set_long_mode(l, LV_LABEL_LONG_DOT); lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
  return l;
}
lv_obj_t* button(lv_obj_t* par, const char* t, int x, int y, int w, int h, UxTapFn fn, void* ctx) {
  lv_obj_t* b = ux_card(par, w, h); lv_obj_set_pos(b, x, y); lv_obj_set_style_radius(b, h / 2, 0);
  lv_obj_t* l = ux_label(b, t, UX_F_BODY_B, ux_pal.text); lv_obj_center(l);
  ux_tappable(b, fn, ctx); return b;
}
Sheet* open(lv_obj_t* page, Kind kind) {
  os_sheet_close();
  s = new Sheet(); s->kind = kind;
  s->root = ux_plain(page, 0, 0, UX_W, UX_H);
  lv_obj_set_style_bg_color(s->root, lv_color_black(), 0); lv_obj_set_style_bg_opa(s->root, LV_OPA_COVER, 0);
  lv_obj_add_flag(s->root, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_remove_flag(s->root, LV_OBJ_FLAG_GESTURE_BUBBLE);
  lv_obj_add_event_cb(s->root, on_gesture, LV_EVENT_GESTURE, nullptr);
  lv_obj_add_event_cb(s->root, on_delete, LV_EVENT_DELETE, s);
  return s;
}

// ── today ──
void section(const char* title, const OsGlanceRow* rows, int n, int total, const char* empty) {
  lv_obj_t* h = ux_label(s->body, title, UX_F_SMALL, ux_pal.accent); lv_obj_set_width(h, UX_W - 60);
  if (!n) { lv_obj_t* l = ux_label(s->body, empty, UX_F_SMALL, ux_pal.text3); lv_obj_set_width(l, UX_W - 60); return; }
  const int lh = lv_font_get_line_height(UX_F_BODY_B);
  for (int i = 0; i < n; i++) {
    lv_obj_t* r = ux_plain(s->body, 0, 0, UX_W - 60, lh + 4);
    lv_obj_t* t = ux_label(r, rows[i].title, UX_F_BODY_B, ux_pal.text);
    lv_obj_set_size(t, UX_W - 60 - (rows[i].when[0] ? 96 : 0), lh); lv_label_set_long_mode(t, LV_LABEL_LONG_DOT);
    if (rows[i].when[0]) { lv_obj_t* w = ux_label(r, rows[i].when, UX_F_CAPTION, ux_pal.text2); lv_obj_align(w, LV_ALIGN_RIGHT_MID, 0, 0); }
  }
  if (total > n) { char m[24]; snprintf(m, sizeof m, "+%d more", total - n); lv_obj_t* l = ux_label(s->body, m, UX_F_CAPTION, ux_pal.text3); lv_obj_set_width(l, UX_W - 60); }
}
void fill_today() {
  lv_obj_clean(s->body);
  if (!taskMirror.hasData()) {
    lv_obj_t* l = ux_label(s->body, "Nothing here yet.\nAdd tasks and reminders\nin the Tasks app.", UX_F_SMALL, ux_pal.text2);
    lv_obj_set_width(l, UX_W - 60); lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    return;
  }
  OS_PSRAM_BSS static OsGlanceRow rows[12];
  int total = 0, n = os_today_tasks(rows, 12, &total);
  section("Tasks", rows, n, total, "No tasks for today");
  n = os_reminders(rows, 12, true, &total);
  section("Reminders", rows, n, total, "No reminders today");
}

// ── quick timer ──
void show_pick() { char b[16]; snprintf(b, sizeof b, "%02u:%02u", (unsigned)(s_pickMs / 60000), (unsigned)(s_pickMs / 1000 % 60)); lv_label_set_text(s->big, b); }
void bump(void* c) {
  if (!s) return;
  int v = (int)(s_pickMs / 1000) + (int)(intptr_t)c;
  v = v < 10 ? 10 : v > 99 * 60 + 50 ? 99 * 60 + 50 : v;
  s_pickMs = (uint32_t)v * 1000; os_haptic(OsHaptic::Tick); show_pick();
}
void pick(void* c) { if (!s) return; s_pickMs = (uint32_t)(intptr_t)c * 60000u; os_haptic(OsHaptic::Tick); show_pick(); }
void start_tap(void*) {
  CountdownTimer& t = os_countdown(); t.set(s_pickMs); t.start(os_millis());
  os_haptic(OsHaptic::Click); os_sheet_close();
}

// ── timer controls ──
void control_tick(lv_timer_t*) {
  if (!s || !os_face_visible()) return;
  CountdownTimer& t = os_countdown();
  const uint32_t left = t.remaining(os_millis());
  if (!t.running() && (!left || left == t.total())) { os_sheet_close(); return; }      // finished or stopped elsewhere
  char b[16]; const uint32_t sec = (left + 999) / 1000; snprintf(b, sizeof b, "%02u:%02u", (unsigned)(sec / 60), (unsigned)(sec % 60));
  if (strcmp(lv_label_get_text(s->big), b)) lv_label_set_text(s->big, b);
  const char* lbl = t.running() ? "Pause" : "Resume";
  if (strcmp(lv_label_get_text(s->btnL), lbl)) lv_label_set_text(s->btnL, lbl);
}
void pause_tap(void*) {
  CountdownTimer& t = os_countdown(); const uint32_t now = os_millis();
  if (t.running()) t.pause(now); else t.start(now);
  os_haptic(OsHaptic::Click); control_tick(nullptr); changed();
}
void stop_tap(void*) { os_countdown().reset(); os_haptic(OsHaptic::Click); os_sheet_close(); }

void due_dismiss(void*) { if (s) os_due_dismiss(s->due.id, s->due.at); os_haptic(OsHaptic::Click); os_sheet_close(); }
void ring_dismiss_tap(void*) { os_alerts_dismiss(); os_sheet_close(); }
}   // namespace

void os_sheet_on_change(void (*fn)(void*), void* ctx) { s_change = fn; s_changeCtx = ctx; }
bool os_sheet_is_open() { return s != nullptr; }
bool os_sheet_close() {
  if (!s) return false;
  Sheet* sh = s; s = nullptr;                       // gone for everyone now; the object dies after this event
  if (sh->timer) { lv_timer_delete(sh->timer); sh->timer = nullptr; }
  os_events_unsubscribe_owner(sh);
  lv_obj_add_flag(sh->root, LV_OBJ_FLAG_HIDDEN);
  lv_obj_delete_async(sh->root);
  changed();
  return true;
}

void os_sheet_today(lv_obj_t* page) {
  open(page, Kind::Today);
  text(s->root, "Today", UX_F_HEAD, ux_pal.text, 28);
  s->body = ux_plain(s->root, 30, 84, UX_W - 60, UX_H - 84 - 24);
  lv_obj_set_flex_flow(s->body, LV_FLEX_FLOW_COLUMN); lv_obj_set_style_pad_row(s->body, 10, 0);
  ux_make_scroll_y(s->body);
  lv_obj_add_flag(s->body, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(s->body, close_click, LV_EVENT_SHORT_CLICKED, nullptr);        // tap anywhere closes
  lv_obj_add_event_cb(s->root, close_click, LV_EVENT_SHORT_CLICKED, nullptr);
  fill_today();
  os_events_subscribe([](const OsEvent&, void* o) { if (s == o) fill_today(); }, s, os_ev_bit(OS_EV_SNAPSHOT_COMMIT) | os_ev_bit(OS_EV_MINUTE_TICK));
  changed();
}

void os_sheet_quick_timer(lv_obj_t* page) {
  open(page, Kind::Quick);
  text(s->root, "Set timer", UX_F_HEAD, ux_pal.text, 28);
  s->big = text(s->root, "", UX_F_CLOCK, ux_pal.text, 76);
  show_pick();
  static const struct { const char* t; int d; } STEP[4] = {{"-1m", -60}, {"+1m", 60}, {"-10s", -10}, {"+10s", 10}};
  for (int i = 0; i < 4; i++) button(s->root, STEP[i].t, 24 + i * 92, 180, 86, 58, bump, (void*)(intptr_t)STEP[i].d);
  static const int MIN[6] = {1, 3, 5, 10, 15, 30};
  for (int i = 0; i < 6; i++) { char t[8]; snprintf(t, sizeof t, "%dm", MIN[i]); button(s->root, t, 30 + (i % 3) * 120, 250 + (i / 3) * 58, 110, 50, pick, (void*)(intptr_t)MIN[i]); }
  lv_obj_t* go = button(s->root, "Start", 95, 374, 220, 60, start_tap, nullptr);
  lv_obj_set_style_bg_color(go, ux_pal.accent, 0); lv_obj_set_style_text_color(lv_obj_get_child(go, 0), os_text_on(ux_pal.accent), 0);
  button(s->root, "Close", 135, 444, 140, 44, close_tap, nullptr);
  changed();
}

void os_sheet_timer_control(lv_obj_t* page) {
  open(page, Kind::Control);
  text(s->root, "Timer", UX_F_HEAD, ux_pal.text, 40);
  s->big = text(s->root, "", UX_F_CLOCK, ux_pal.text, 120);
  s->btnL = lv_obj_get_child(button(s->root, "Pause", 30, 250, 170, 70, pause_tap, nullptr), 0);
  button(s->root, "Stop", 210, 250, 170, 70, stop_tap, nullptr);
  button(s->root, "Close", 135, 410, 140, 52, close_tap, nullptr);
  s->timer = lv_timer_create(control_tick, 100, nullptr);
  control_tick(nullptr);
  changed();
}

void os_sheet_due(lv_obj_t* page, const OsDue& due) {
  open(page, Kind::Due); s->due = due;
  text(s->root, "Reminder", UX_F_SMALL, ux_pal.text2, 70);
  text(s->root, due.label, UX_F_HEAD, ux_pal.text, 120);
  char b[40]; snprintf(b, sizeof b, "%s  -  in %d min", due.time, due.minutes);
  text(s->root, b, UX_F_BODY_B, ux_pal.text2, 184);
  button(s->root, "Dismiss", 75, 290, 260, 64, due_dismiss, nullptr);
  button(s->root, "Close", 135, 400, 140, 52, close_tap, nullptr);
  changed();
}

void os_sheet_ringing(lv_obj_t* page, const char* label) {
  open(page, Kind::Ringing);
  text(s->root, label, UX_F_HEAD, ux_pal.text, 140);
  button(s->root, "Dismiss", 75, 290, 260, 64, ring_dismiss_tap, nullptr);
  button(s->root, "Close", 135, 400, 140, 52, close_tap, nullptr);
  changed();
}
