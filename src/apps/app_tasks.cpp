// Tasks + reminders: the board's planner (toggles are optimistic and queued as ops; the board stays authoritative)
// plus items added here, which live on the watch only.
#include "os/shell.h"
#include "os/task_mirror.h"
#include "os/ventuno_link.h"
#include "os/os_events.h"
#include "os/os_time.h"
#include "os/os_port.h"
#include "os/os_util.h"
#include "ux_widgets.h"
#include "ux_nav.h"
#include "os/os_hardware.h"
#include <stdio.h>
#include <string.h>

namespace {
static_assert(OS_MAX_TASKS >= OS_MAX_ALARMS, "rows[] is sized for the larger list");
const int MAX_ROWS = 2 * OS_MAX_TASKS;          // the board's and the watch's own
const int TEXT_MAX = 40;
const int PULL_PX = 90;                       // finger travel downwards from the top of the list, then let go, to sync
const uint32_t SYNC_WAIT_MS = 10000;

// Each row's event user_data is its INDEX here. (Board ids are strings, and a 32-bit intptr_t cannot carry more anyway.)
struct RowRef { char id[VL_ID_MAX]; };
struct TasksUI {
  AppCtx* ctx; lv_obj_t *page, *list, *tabT, *tabA, *tabTL, *tabAL, *status, *confirm = nullptr;
  int tab = 0, shownTab = -1; bool dirty = true;
  uint32_t sig = 0, statusSig = 0, refused = 0;
  bool longFired = false;                     // swallow the tap that follows a long press
  bool pulled = false, pullArmed = false; int pullFrom = 0;
  uint32_t syncAt = 0, syncBase = 0;          // a user sync waiting for its snapshot
  RowRef rows[MAX_ROWS];
  char delId[VL_ID_MAX]; int delTab = 0;
  // the "new item" editor
  lv_obj_t *edit = nullptr, *editText = nullptr, *keys = nullptr, *wheelH = nullptr, *wheelM = nullptr, *wheelAp = nullptr, *repeatL = nullptr;
  char text[TEXT_MAX + 1] = ""; int minutes = 0; bool daily = false, digits = false, shift = false;
};
TasksUI* ui = nullptr;

void tap_row(void* c) {
  if (!ui || ui->longFired) return;
  const char* id = ui->rows[(intptr_t)c].id;
  bool ok = false;
  if (ui->shownTab == 0) { OsTask t; if (taskMirror.findTask(id, &t)) ok = ventunoLink.setTaskDone(id, !t.done); }
  else { OsAlarmRec a; if (taskMirror.findAlarm(id, &a)) ok = ventunoLink.setAlarmEnabled(id, !a.enabled); }
  if (ok) os_haptic(OsHaptic::Click);
  ui->dirty = true;
}
void close_confirm() { if (ui && ui->confirm) { lv_obj_delete_async(ui->confirm); ui->confirm = nullptr; } }
void delete_no(void*) { close_confirm(); }
void delete_yes(void*) {
  if (!ui || !ui->confirm) return;
  if (ui->delTab == 0) ventunoLink.deleteTask(ui->delId); else ventunoLink.deleteAlarm(ui->delId);
  close_confirm(); ui->dirty = true;
}
// Own dialog: the shared ux_confirm labels its button "ERASE EVERYTHING". This one also dies with the app page.
void open_confirm() {
  lv_obj_t* s = ux_plain(ui->page, 0, 0, UX_W, UX_H);
  lv_obj_set_style_bg_color(s, lv_color_black(), 0); lv_obj_set_style_bg_opa(s, LV_OPA_90, 0);
  lv_obj_add_flag(s, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_flex_flow(s, LV_FLEX_FLOW_COLUMN); lv_obj_set_flex_align(s, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_row(s, 18, 0);
  ux_label(s, ui->delTab == 0 ? "Delete task?" : "Delete reminder?", UX_F_HEAD, ux_pal.text);
  ux_label(s, TaskMirror::isLocal(ui->delId) ? "This cannot be undone" : "It is also removed on the board", UX_F_CAPTION, ux_pal.text3);
  os_pill_button(s, "Delete", 260, delete_yes, nullptr, true);
  os_pill_button(s, "Cancel", 260, delete_no, nullptr, false);
  ui->confirm = s;
}
void row_press_cb(lv_event_t* e) {
  if (!ui) return;
  lv_event_code_t c = lv_event_get_code(e);
  if (c == LV_EVENT_PRESSED) ui->longFired = false;
  else if (c == LV_EVENT_LONG_PRESSED && !ui->confirm) {
    ui->longFired = true;
    os_strlcpy(ui->delId, sizeof ui->delId, ui->rows[(intptr_t)lv_event_get_user_data(e)].id);
    ui->delTab = ui->shownTab;
    os_haptic(OsHaptic::Click);
    open_confirm();
  }
}
void trash_tap(void* c) {
  if (!ui || ui->confirm) return;
  os_strlcpy(ui->delId, sizeof ui->delId, ui->rows[(intptr_t)c].id);
  ui->delTab = ui->shownTab; os_haptic(OsHaptic::Click); open_confirm();
}

// ── new item: a full-screen keyboard, then (reminders) a time wheel ──
const char* const KEYS_ABC[] = {"q","w","e","r","t","y","u","i","o","p","\n", "a","s","d","f","g","h","j","k","l","\n",
                                "Aa","z","x","c","v","b","n","m","Del","\n", "123","Space",".",""};
const char* const KEYS_CAP[] = {"Q","W","E","R","T","Y","U","I","O","P","\n", "A","S","D","F","G","H","J","K","L","\n",
                                "Aa","Z","X","C","V","B","N","M","Del","\n", "123","Space",".",""};
const char* const KEYS_123[] = {"1","2","3","4","5","6","7","8","9","0","\n", "-","/",":",";","(",")","&","@","\n",
                                "#","+","=",",","?","!","'","%","Del","\n", "ABC","Space",".",""};
// Letters type on release and do not repeat (so a finger can slide to the right key); Del repeats while held.
void set_keys() {
  lv_obj_t* m = ui->keys;
  const char* const* map = ui->digits ? KEYS_123 : ui->shift ? KEYS_CAP : KEYS_ABC;
  lv_buttonmatrix_set_map(m, map);
  lv_buttonmatrix_set_button_ctrl_all(m, (lv_buttonmatrix_ctrl_t)(LV_BUTTONMATRIX_CTRL_CLICK_TRIG | LV_BUTTONMATRIX_CTRL_NO_REPEAT));
  for (uint32_t id = 0, k = 0; map[k][0]; k++) {
    if (!strcmp(map[k], "\n")) continue;
    if (!strcmp(map[k], "Del")) lv_buttonmatrix_clear_button_ctrl(m, id, (lv_buttonmatrix_ctrl_t)(LV_BUTTONMATRIX_CTRL_CLICK_TRIG | LV_BUTTONMATRIX_CTRL_NO_REPEAT));
    lv_buttonmatrix_set_button_width(m, id, !strcmp(map[k], "Space") ? 5 : (!strcmp(map[k], "Del") || !strcmp(map[k], "123") || !strcmp(map[k], "ABC") || !strcmp(map[k], "Aa")) ? 2 : 1);
    id++;
  }
}
void editor_close() {
  if (!ui || !ui->edit) return;
  lv_obj_delete_async(ui->edit); ui->edit = nullptr; ui->keys = nullptr; ui->dirty = true;
}
void cancel_tap(void*) { editor_close(); }
void show_text() {
  char b[TEXT_MAX + 2]; snprintf(b, sizeof b, "%s_", ui->text);
  lv_label_set_text(ui->editText, b);
}
void save_item() {
  const bool ok = ui->tab == 0 ? ventunoLink.addTask(ui->text) : ventunoLink.addReminder(ui->text, ui->minutes, ui->daily);
  if (ok) { os_haptic(OsHaptic::Ok); editor_close(); }
  else ux_toast(ui->tab == 1 && !os_time_local_seconds() ? "Set the time first" : "Could not save: list full?", UX_TOAST_ERROR);
}
// 12-hour wheels -> minute of day
void read_wheels() {
  const int h = (int)((lv_roller_get_selected(ui->wheelH) % 12) + 1) % 12;          // "12" counts as 0
  const int min = (int)(lv_roller_get_selected(ui->wheelM) % 60);
  ui->minutes = (h + (lv_roller_get_selected(ui->wheelAp) ? 12 : 0)) * 60 + min;
}
void save_tap(void*) { if (ui && ui->edit) { read_wheels(); save_item(); } }
void repeat_tap(void*) { if (!ui || !ui->edit) return; ui->daily = !ui->daily; os_haptic(OsHaptic::Tick); lv_label_set_text(ui->repeatL, ui->daily ? "Every day" : "Once"); }
void wheel_cb(lv_event_t*) { os_haptic(OsHaptic::Tick); }
lv_obj_t* wheel(lv_obj_t* par, const char* options, int x, int w, lv_roller_mode_t mode, int selected) {
  lv_obj_t* r = lv_roller_create(par);
  lv_roller_set_options(r, options, mode);
  lv_obj_set_style_text_font(r, UX_F_BODY_B, 0); lv_obj_set_style_text_color(r, ux_pal.text3, 0);
  lv_obj_set_style_text_font(r, UX_F_HEAD, LV_PART_SELECTED); lv_obj_set_style_text_color(r, ux_pal.text, LV_PART_SELECTED);
  lv_obj_set_style_bg_color(r, lv_color_black(), 0); lv_obj_set_style_bg_opa(r, LV_OPA_COVER, 0); lv_obj_set_style_border_width(r, 0, 0);
  lv_obj_set_style_bg_color(r, ux_pal.surface, LV_PART_SELECTED); lv_obj_set_style_bg_opa(r, LV_OPA_COVER, LV_PART_SELECTED);
  lv_obj_set_style_text_line_space(r, 26, 0);
  lv_obj_set_style_anim_duration(r, 260, 0);
  lv_obj_set_width(r, w); lv_roller_set_visible_row_count(r, 3); lv_obj_set_height(r, 230); lv_obj_set_pos(r, x, 78);
  lv_roller_set_selected(r, selected, LV_ANIM_OFF);
  lv_obj_remove_flag(r, LV_OBJ_FLAG_GESTURE_BUBBLE);
  lv_obj_add_event_cb(r, wheel_cb, LV_EVENT_VALUE_CHANGED, nullptr);
  return r;
}
void open_time_step() {
  lv_obj_clean(ui->edit); ui->keys = ui->editText = nullptr;
  lv_obj_t* t = ux_label(ui->edit, ui->text, UX_F_SMALL, ux_pal.text2); lv_obj_set_size(t, UX_W - 100, lv_font_get_line_height(UX_F_SMALL));
  lv_label_set_long_mode(t, LV_LABEL_LONG_DOT); lv_obj_set_style_text_align(t, LV_TEXT_ALIGN_CENTER, 0); lv_obj_set_pos(t, 50, 34);
  static char hours[48], mins[200];
  hours[0] = mins[0] = 0;
  for (int i = 1, n = 0; i <= 12; i++) n += snprintf(hours + n, sizeof hours - n, i < 12 ? "%d\n" : "%d", i);
  for (int i = 0, n = 0; i < 60; i++) n += snprintf(mins + n, sizeof mins - n, i < 59 ? "%02d\n" : "%02d", i);
  const int h = ui->minutes / 60;
  ui->wheelH = wheel(ui->edit, hours, 30, 106, LV_ROLLER_MODE_INFINITE, (h + 11) % 12);
  ui->wheelM = wheel(ui->edit, mins, 150, 106, LV_ROLLER_MODE_INFINITE, ui->minutes % 60);
  ui->wheelAp = wheel(ui->edit, "AM\nPM", 270, 110, LV_ROLLER_MODE_NORMAL, h >= 12 ? 1 : 0);
  lv_obj_t* b = ux_card(ui->edit, 200, 48); lv_obj_set_pos(b, 105, 322); lv_obj_set_style_radius(b, 24, 0); lv_obj_set_style_pad_all(b, 0, 0);
  ui->repeatL = ux_label(b, ui->daily ? "Every day" : "Once", UX_F_BODY_B, ux_pal.text); lv_obj_center(ui->repeatL);
  ux_tappable(b, repeat_tap, nullptr);
  lv_obj_t* s = os_pill_button(ui->edit, "Set", 220, save_tap, nullptr, false); lv_obj_set_pos(s, 95, 380);
  lv_obj_t* c = ux_plain(ui->edit, 105, 446, 200, 44);
  lv_obj_t* cl = ux_label(c, "Cancel", UX_F_SMALL, ux_pal.text2); lv_obj_center(cl); ux_tappable(c, cancel_tap, nullptr);
}
void done_tap(void*) {
  if (!ui || !ui->edit || !ui->keys) return;
  while (strlen(ui->text) && ui->text[strlen(ui->text) - 1] == ' ') ui->text[strlen(ui->text) - 1] = 0;
  if (!ui->text[0]) { ux_toast("Type a name first", UX_TOAST_INFO); return; }
  if (ui->tab == 0) save_item(); else open_time_step();
}
void key_cb(lv_event_t* e) {
  if (!ui || !ui->edit || !ui->keys) return;
  lv_obj_t* m = (lv_obj_t*)lv_event_get_target(e);
  const uint32_t id = lv_buttonmatrix_get_selected_button(m);
  if (id == LV_BUTTONMATRIX_BUTTON_NONE) return;
  const char* k = lv_buttonmatrix_get_button_text(m, id);
  const size_t n = strlen(ui->text);
  bool remap = false;
  if (!strcmp(k, "Del")) { if (n) ui->text[n - 1] = 0; }
  else if (!strcmp(k, "123") || !strcmp(k, "ABC")) { ui->digits = !ui->digits; remap = true; }
  else if (!strcmp(k, "Aa")) { ui->shift = !ui->shift; remap = true; }
  else if (n < TEXT_MAX) {
    const bool space = !strcmp(k, "Space");
    if (space && !n) return;
    ui->text[n] = space ? ' ' : k[0]; ui->text[n + 1] = 0;
    if (ui->shift) { ui->shift = false; remap = true; }                // one capital, like a phone
  }
  if (!ui->text[0] && !ui->digits && !ui->shift) { ui->shift = true; remap = true; }
  os_haptic(OsHaptic::Tick); show_text();
  if (remap) set_keys();
}
void add_tap(void*) {
  if (!ui || ui->edit || ui->confirm) return;
  ui->text[0] = 0; ui->digits = false; ui->daily = false; ui->shift = true;
  const int64_t now = os_time_local_seconds();
  ui->minutes = now ? (int)(((now / 3600 + 1) % 24) * 60) : 9 * 60;                // the next full hour
  lv_obj_t* s = ux_plain(ui->page, 0, 0, UX_W, UX_H);
  lv_obj_set_style_bg_color(s, lv_color_black(), 0); lv_obj_set_style_bg_opa(s, LV_OPA_COVER, 0);
  lv_obj_add_flag(s, LV_OBJ_FLAG_CLICKABLE); lv_obj_remove_flag(s, LV_OBJ_FLAG_GESTURE_BUBBLE);    // a swipe while typing is not "back"
  ui->edit = s;
  // top bar, inset for the rounded corners
  lv_obj_t* c = ux_plain(s, 28, 18, 110, 48);
  lv_obj_t* cl = ux_label(c, "Cancel", UX_F_SMALL, ux_pal.text2); lv_obj_align(cl, LV_ALIGN_LEFT_MID, 0, 0); ux_tappable(c, cancel_tap, nullptr);
  lv_obj_t* d = os_pill_button(s, ui->tab == 0 ? "Save" : "Next", 110, done_tap, nullptr, false); lv_obj_set_pos(d, 274, 14); lv_obj_set_height(d, 52);
  ui->editText = ux_label(s, "_", UX_F_BODY_B, ux_pal.text); lv_obj_set_size(ui->editText, UX_W - 48, 84); lv_obj_set_pos(ui->editText, 24, 82);
  lv_label_set_long_mode(ui->editText, LV_LABEL_LONG_WRAP);
  lv_obj_t* m = lv_buttonmatrix_create(s);
  lv_obj_set_size(m, UX_W, 302); lv_obj_set_pos(m, 0, 172);
  lv_obj_set_style_bg_opa(m, LV_OPA_TRANSP, 0); lv_obj_set_style_border_width(m, 0, 0);
  lv_obj_set_style_pad_all(m, 3, 0); lv_obj_set_style_pad_row(m, 7, 0); lv_obj_set_style_pad_column(m, 3, 0);
  lv_obj_set_style_bg_color(m, ux_pal.surface, LV_PART_ITEMS); lv_obj_set_style_text_color(m, ux_pal.text, LV_PART_ITEMS);
  lv_obj_set_style_bg_color(m, ux_pal.accent, (lv_style_selector_t)LV_PART_ITEMS | (lv_style_selector_t)LV_STATE_PRESSED);
  lv_obj_set_style_text_font(m, UX_F_BODY_B, LV_PART_ITEMS); lv_obj_set_style_radius(m, 9, LV_PART_ITEMS); lv_obj_set_style_shadow_width(m, 0, LV_PART_ITEMS);
  lv_obj_add_event_cb(m, key_cb, LV_EVENT_VALUE_CHANGED, nullptr);
  ui->keys = m;
  set_keys();
  show_text();
}
void tab_tap(void* c) { if (!ui) return; ui->tab = (int)(intptr_t)c; ui->dirty = true; }
void start_sync() {
  ventunoLink.requestResync(); ventunoLink.requestWidgets();
  if (ventunoLink.connected()) { ui->syncAt = os_millis() | 1; ui->syncBase = ventunoLink.statSnapshots(); ux_toast("Sync requested", UX_TOAST_INFO); }
  else ux_toast("Waiting for the board", UX_TOAST_INFO);
}
void sync_tap(void*) { if (ui) start_sync(); }
// Pull to refresh follows the finger rather than LVGL's scroll events: a list shorter than the screen never scrolls.
void pull_cb(lv_event_t* e) {
  lv_indev_t* in = lv_indev_active();
  if (!ui || !in) return;
  lv_event_code_t c = lv_event_get_code(e);
  lv_point_t p; lv_indev_get_point(in, &p);
  if (c == LV_EVENT_PRESSED) { ui->pullFrom = p.y; ui->pullArmed = lv_obj_get_scroll_y(ui->list) <= 0; ui->pulled = false; }
  else if (c == LV_EVENT_PRESSING) { if (ui->pullArmed && !ui->longFired) ui->pulled = p.y - ui->pullFrom >= PULL_PX; }   // pushing back up cancels
  else if (c == LV_EVENT_RELEASED || c == LV_EVENT_PRESS_LOST) { bool go = ui->pulled; ui->pulled = ui->pullArmed = false; if (go) start_sync(); }
}

void add_row(int i, const char* id, lv_obj_t* r) {
  os_strlcpy(ui->rows[i].id, sizeof ui->rows[i].id, id);
  lv_obj_t* del = ux_plain(r, 0, 0, 48, 52);                                     // its own tap: the row does not see it
  lv_obj_t* ic = ux_icon(del, UX_I_TRASH, UX_ICON_S, ux_pal.text3); lv_obj_center(ic);
  ux_tappable(del, trash_tap, (void*)(intptr_t)i);
  ux_tappable(r, tap_row, (void*)(intptr_t)i);
  lv_obj_add_flag(r, LV_OBJ_FLAG_EVENT_BUBBLE);                                  // lets a drag on a row reach pull_cb
  lv_obj_add_event_cb(r, row_press_cb, LV_EVENT_PRESSED, (void*)(intptr_t)i);
  lv_obj_add_event_cb(r, row_press_cb, LV_EVENT_LONG_PRESSED, (void*)(intptr_t)i);
}
void message(const char* text) {
  lv_obj_t* l = ux_label(ui->list, text, UX_F_SMALL, ux_pal.text3);
  lv_obj_set_width(l, UX_W - 60); lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
}

uint32_t fnv(uint32_t h, const void* p, size_t n) { const uint8_t* b = (const uint8_t*)p; while (n--) h = (h ^ *b++) * 16777619u; return h; }
uint32_t fnvs(uint32_t h, const char* s) { return fnv(h, s, strlen(s) + 1); }
// What the list would show. A snapshot that changes none of it must not redraw (or move) anything.
uint32_t content_sig() {
  uint32_t h = 2166136261u;
  uint8_t head[2] = {(uint8_t)ui->tab, (uint8_t)taskMirror.everSynced()}; h = fnv(h, head, sizeof head);
  h = fnv(h, &ux_pal.accent, sizeof ux_pal.accent);
  if (ui->tab == 0) {
    OsTask t; for (int i = 0; taskMirror.taskAt(i, &t); i++) { h = fnvs(h, t.id); h = fnvs(h, t.title); h = fnvs(h, t.date); h = fnvs(h, t.time); h = fnv(h, &t.done, 1); }
  } else {
    OsAlarmRec a; for (int i = 0; taskMirror.alarmAt(i, &a); i++) { h = fnvs(h, a.id); h = fnvs(h, a.label); h = fnvs(h, a.time); h = fnv(h, &a.repeat, 1); h = fnv(h, &a.enabled, 1); }
  }
  return h;
}

void rebuild() {
  int32_t keep = ui->tab == ui->shownTab ? lv_obj_get_scroll_y(ui->list) : 0;
  ui->shownTab = ui->tab;
  lv_obj_clean(ui->list);
  { lv_color_t a = ui->tab == 0 ? ux_pal.accent : ux_pal.surface, b = ui->tab == 1 ? ux_pal.accent : ux_pal.surface;
    lv_obj_set_style_bg_color(ui->tabT, a, 0); lv_obj_set_style_text_color(ui->tabTL, os_text_on(a), 0);      // label always contrasts with its fill
    lv_obj_set_style_bg_color(ui->tabA, b, 0); lv_obj_set_style_text_color(ui->tabAL, os_text_on(b), 0); }
  os_pill_button(ui->list, ui->tab == 0 ? "+ New task" : "+ New reminder", 260, add_tap, nullptr, false);
  if (ui->tab == 0) {
    OsTask t;
    int i = 0;
    for (; i < MAX_ROWS && taskMirror.taskAt(i, &t); i++) {
      char sub[24] = ""; if (t.date[0]) snprintf(sub, sizeof sub, "%s %s", t.date + 5, t.time); else os_strlcpy(sub, sizeof sub, t.time);
      lv_obj_t* r = os_row(ui->list, t.title, sub, t.done ? UX_I_CHECK : UX_I_STAR, t.done ? ux_pal.ok : ux_pal.text3);
      if (t.done) lv_obj_set_style_opa(r, LV_OPA_60, 0);
      add_row(i, t.id, r);
    }
    if (!i) message("Nothing to do.");
  } else {
    OsAlarmRec a;
    int i = 0;
    for (; i < MAX_ROWS && taskMirror.alarmAt(i, &a); i++) {
      char sub[48], when[12]; int mins = 0;
      if (os_parse_hhmm(a.time, &mins)) os_format_hhmm(when, sizeof when, mins / 60, mins % 60, true); else os_strlcpy(when, sizeof when, a.time);
      snprintf(sub, sizeof sub, "%s  %s", when, a.repeat == OsRepeat::Once ? "once" : a.repeat == OsRepeat::Daily ? "daily" : a.repeat == OsRepeat::Weekly ? "weekly" : "repeats");
      lv_obj_t* r = os_row(ui->list, a.label, sub, UX_I_CLOCK, a.enabled ? ux_pal.accent : ux_pal.text3);
      if (!a.enabled) lv_obj_set_style_opa(r, LV_OPA_50, 0);
      add_row(i, a.id, r);
    }
    if (!i) message("No reminders.");
  }
  lv_obj_update_layout(ui->list);
  if (keep > 0) {
    int32_t max = lv_obj_get_scroll_y(ui->list) + lv_obj_get_scroll_bottom(ui->list);   // furthest valid position
    lv_obj_scroll_to_y(ui->list, keep < max ? keep : (max > 0 ? max : 0), LV_ANIM_OFF);
  }
}
void refresh_status() {
  int n = ventunoLink.pendingChanges();
  char b[72];
  if (n) snprintf(b, sizeof b, "%s  -  %d change%s pending", os_link_text(ventunoLink.state()), n, n == 1 ? "" : "s");
  else snprintf(b, sizeof b, "%s%s", os_link_text(ventunoLink.state()), taskMirror.everSynced() ? "  -  up to date" : "");
  uint32_t h = fnvs(2166136261u, b);
  if (h != ui->statusSig) { ui->statusSig = h; lv_label_set_text(ui->status, b); }     // no redraw when unchanged
}
void tick(lv_timer_t*) {
  if (!ui) return;
  if (ui->syncAt) {
    if (ventunoLink.statSnapshots() != ui->syncBase) { ui->syncAt = 0; ux_toast("Planner updated", UX_TOAST_INFO); }
    else if ((uint32_t)(os_millis() - ui->syncAt) > SYNC_WAIT_MS) { ui->syncAt = 0; ux_toast("No reply from the board", UX_TOAST_INFO); }
  }
  if (ventunoLink.refusedChanges() != ui->refused) { ui->refused = ventunoLink.refusedChanges(); ux_toast("The board did not apply a change", UX_TOAST_INFO); }
  refresh_status();
  if (ui->dirty) {
    ui->dirty = false;
    uint32_t s = content_sig();
    if (s != ui->sig || ui->tab != ui->shownTab) { ui->sig = s; rebuild(); }
  }
}
void on_ev(const OsEvent&, void*) { if (ui) ui->dirty = true; }

class TasksApp : public WatchApp {
public:
  const OsAppInfo& info() const override { static const OsAppInfo i = {"tasks", "Tasks", UX_I_LIST, 1, true}; return i; }
  lv_obj_t* create(AppCtx& c) override {
    ui = new TasksUI(); ui->ctx = &c; ui->refused = ventunoLink.refusedChanges();
    ui->page = os_app_page("Tasks");
    lv_obj_t* bar = ux_plain(ui->page, 0, UX_TITLE_H + 2, UX_W, 56);
    lv_obj_set_flex_flow(bar, LV_FLEX_FLOW_ROW); lv_obj_set_flex_align(bar, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER); lv_obj_set_style_pad_column(bar, 10, 0);
    ui->tabT = ux_card(bar, 118, 44); lv_obj_set_style_radius(ui->tabT, 22, 0); ui->tabTL = ux_label(ui->tabT, "Tasks", UX_F_SMALL, ux_pal.text); lv_obj_center(ui->tabTL); ux_tappable(ui->tabT, tab_tap, (void*)0);
    ui->tabA = ux_card(bar, 150, 44); lv_obj_set_style_radius(ui->tabA, 22, 0); ui->tabAL = ux_label(ui->tabA, "Reminders", UX_F_SMALL, ux_pal.text); lv_obj_center(ui->tabAL); ux_tappable(ui->tabA, tab_tap, (void*)1);
    lv_obj_t* sy = ux_card(bar, 76, 44); lv_obj_set_style_radius(sy, 22, 0); lv_obj_center(ux_icon(sy, UX_I_REFRESH, UX_ICON_S, ux_pal.text2)); ux_tappable(sy, sync_tap, nullptr);
    ui->list = ux_plain(ui->page, 0, UX_TITLE_H + 62, UX_W, UX_H - UX_TITLE_H - 62 - 40);
    lv_obj_set_flex_flow(ui->list, LV_FLEX_FLOW_COLUMN); lv_obj_set_flex_align(ui->list, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(ui->list, 8, 0); lv_obj_set_style_pad_bottom(ui->list, 30, 0); ux_make_scroll_y(ui->list);
    lv_obj_add_event_cb(ui->list, pull_cb, LV_EVENT_ALL, nullptr);      // its own presses and (bubbled) presses on rows
    ui->status = ux_label(ui->page, "", UX_F_CAPTION, ux_pal.text3); lv_obj_set_width(ui->status, UX_W); lv_obj_set_style_text_align(ui->status, LV_TEXT_ALIGN_CENTER, 0); lv_obj_set_pos(ui->status, 0, UX_H - 34);
    c.timer(tick, 120, nullptr);
    c.subscribe(on_ev, nullptr, os_ev_bit(OS_EV_SNAPSHOT_COMMIT) | os_ev_bit(OS_EV_LINK_STATE) | os_ev_bit(OS_EV_SETTINGS_CHANGED));
    return ui->page;
  }
  bool onBack() override {
    if (ui && ui->edit) { editor_close(); return true; }
    return false;
  }
  void destroy() override { delete ui; ui = nullptr; }
};
TasksApp inst;
}
WatchApp* os_app_tasks() { return &inst; }
