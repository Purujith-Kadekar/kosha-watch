// Clock: stopwatch + countdown timer. State lives in the kernel (os_timers), so both keep running after the app closes.
#include "os/shell.h"
#include "os/os_timers.h"
#include "os/os_chrome.h"
#include "os/os_port.h"
#if defined(OS_HAVE_POWER) || __has_include("os/os_power.h")
#include "os/os_power.h"
#endif
#include "ux_widgets.h"
#include "os/os_hardware.h"
#include <stdio.h>
#include <string.h>

namespace {
struct CUI { lv_obj_t *page, *big, *sub, *btnA, *btnAL, *btnB, *btnBL, *tabS, *tabT, *tabSL, *tabTL, *presets, *chip[6], *chipL[6]; int tab = 0; int sel = -1; lv_timer_t* timer = nullptr; };
static const int PRESET_MIN[6] = {1, 3, 5, 10, 15, 30};
// A selectable control: filled with the accent colour when selected, plain surface otherwise — and the label ALWAYS contrasts
// with whatever it sits on (black on a white/light accent, white on a dark one).
static void style_sel(lv_obj_t* bg, lv_obj_t* label, bool selected) {
  lv_color_t fill = selected ? ux_pal.accent : ux_pal.surface;
  lv_obj_set_style_bg_color(bg, fill, 0); lv_obj_set_style_text_color(label, os_text_on(fill), 0);
}
CUI* ui = nullptr;
int wantTab = -1;                             // one-shot request from the face (os_clock_request_tab)

void fmt_ms(char* o, size_t n, uint32_t ms, bool cs) {
  uint32_t m = ms / 60000, s = ms / 1000 % 60, c = ms / 10 % 100;
  if (cs && m >= 60) snprintf(o, n, "%u:%02u:%02u.%02u", (unsigned)(m / 60), (unsigned)(m % 60), (unsigned)s, (unsigned)c);
  else if (cs) snprintf(o, n, "%02u:%02u.%02u", (unsigned)m, (unsigned)s, (unsigned)c); else snprintf(o, n, "%02u:%02u", (unsigned)m, (unsigned)s);
}
// Set only on change: every LVGL setter invalidates the object, even with an identical value (battery).
void set_text(lv_obj_t* l, const char* t) { if (strcmp(lv_label_get_text(l), t)) lv_label_set_text(l, t); }
void set_hidden(lv_obj_t* o, bool h) { if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN) == h) return; if (h) lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN); else lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN); }
void refresh();
void act_a(void*) {                    // Start / Stop  |  Start / Pause
  uint32_t now = os_millis(); os_haptic(OsHaptic::Click);
  if (ui->tab == 0) { Stopwatch& s = os_stopwatch(); if (s.running()) s.stop(now); else s.start(now); }
  else { CountdownTimer& t = os_countdown(); if (t.running()) t.pause(now); else { if (t.remaining(now) == 0) t.reset(); t.start(now); } }
  refresh();
}
void act_b(void*) {                    // Lap / Reset
  uint32_t now = os_millis(); os_haptic(OsHaptic::Tick);
  if (ui->tab == 0) { Stopwatch& s = os_stopwatch(); if (s.running()) s.lap(now); else s.reset(); }
  else os_countdown().reset();
  refresh();
}
void set_tab(void* c) { ui->tab = (int)(intptr_t)c; if (ui->tab == 1 && os_countdown().total() == 0) os_countdown().set(5 * 60000); refresh(); }
void preset(void* c) { CountdownTimer& t = os_countdown(); if (t.running()) return; t.set((uint32_t)(intptr_t)c * 60000u); refresh(); }

void refresh() {
  if (!ui) return;
  uint32_t now = os_millis(); char b[32];
  int sel = ui->tab;                                    // bit 0 = tab, bits 1..6 = selected preset chip
  for (int i = 0; i < 6; i++) if (os_countdown().total() == (uint32_t)PRESET_MIN[i] * 60000u) sel |= 2 << i;
  if (sel != ui->sel) {
    ui->sel = sel;
    style_sel(ui->tabS, ui->tabSL, ui->tab == 0); style_sel(ui->tabT, ui->tabTL, ui->tab == 1);
    for (int i = 0; i < 6; i++) style_sel(ui->chip[i], ui->chipL[i], (sel & (2 << i)) != 0);
  }
  if (ui->tab == 0) {
    Stopwatch& s = os_stopwatch(); fmt_ms(b, sizeof b, s.elapsed(now), true); set_text(ui->big, b);
    set_text(ui->btnAL, s.running() ? "Stop" : "Start"); set_text(ui->btnBL, s.running() ? "Lap" : "Reset");
    set_hidden(ui->presets, true);
    char l[200] = ""; int n = s.laps(); size_t o = 0;
    for (int i = n - 1; i >= 0 && i >= n - 5; i--) { char t[24]; fmt_ms(t, sizeof t, s.lapAt(i), true); o += snprintf(l + o, sizeof l - o, "Lap %d   %s\n", s.lapNumber(i), t); }
    set_text(ui->sub, l);
  } else {
    CountdownTimer& t = os_countdown(); fmt_ms(b, sizeof b, t.remaining(now) + 999, false); set_text(ui->big, b);
    set_text(ui->btnAL, t.running() ? "Pause" : "Start"); set_text(ui->btnBL, "Reset");
    set_hidden(ui->presets, t.running());
    set_text(ui->sub, t.running() ? "Keeps running if you leave" : "Pick a length");
  }
  if (ui->timer) lv_timer_set_period(ui->timer, ui->tab == 0 && os_stopwatch().running() ? 50 : 200);   // hundredths need 20 Hz, seconds do not
}
void tick(lv_timer_t*) { if (os_face_visible()) refresh(); }   // nothing to draw while the panel is dark
lv_obj_t* pill(lv_obj_t* par, const char* txt, int w, int x, int y, UxTapFn f, void* c, lv_obj_t** lbl) {
  lv_obj_t* b = ux_card(par, w, 64); lv_obj_set_pos(b, x, y); lv_obj_set_style_radius(b, 32, 0);
  lv_obj_t* l = ux_label(b, txt, UX_F_BODY_B, ux_pal.text); lv_obj_center(l); if (lbl) *lbl = l; ux_tappable(b, f, c); return b;
}
class ClockApp : public WatchApp {
public:
  const OsAppInfo& info() const override { static const OsAppInfo i = {"clock", "Clock", UX_I_CLOCK, 5, true}; return i; }
  lv_obj_t* create(AppCtx& c) override {
    ui = new CUI(); ui->page = os_app_page("Clock");
    ui->tabS = pill(ui->page, "Stopwatch", 170, 30, UX_TITLE_H + 6, set_tab, (void*)0, &ui->tabSL); lv_obj_set_height(ui->tabS, 48);
    ui->tabT = pill(ui->page, "Timer", 170, 210, UX_TITLE_H + 6, set_tab, (void*)1, &ui->tabTL); lv_obj_set_height(ui->tabT, 48);
    ui->big = ux_label(ui->page, "00:00", UX_F_BIG, ux_pal.text); lv_obj_set_width(ui->big, UX_W); lv_obj_set_style_text_align(ui->big, LV_TEXT_ALIGN_CENTER, 0); lv_obj_set_pos(ui->big, 0, UX_TITLE_H + 80);
    ui->btnA = pill(ui->page, "Start", 170, 30, UX_TITLE_H + 170, act_a, nullptr, &ui->btnAL);
    ui->btnB = pill(ui->page, "Lap", 170, 210, UX_TITLE_H + 170, act_b, nullptr, &ui->btnBL);
    ui->sub = ux_label(ui->page, "", UX_F_SMALL, ux_pal.text2); lv_obj_set_width(ui->sub, UX_W - 80); lv_obj_set_pos(ui->sub, 60, UX_TITLE_H + 252);   // laps (stopwatch) / hint (timer)
    ui->presets = ux_plain(ui->page, 0, UX_TITLE_H + 280, UX_W, 130);
    lv_obj_set_flex_flow(ui->presets, LV_FLEX_FLOW_ROW_WRAP); lv_obj_set_flex_align(ui->presets, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER); lv_obj_set_style_pad_all(ui->presets, 10, 0); lv_obj_set_style_pad_gap(ui->presets, 10, 0);
    for (int k = 0; k < 6; k++) {
      char t[8]; snprintf(t, sizeof t, "%dm", PRESET_MIN[k]);
      lv_obj_t* ch = ux_card(ui->presets, 100, 44); lv_obj_set_style_radius(ch, 22, 0);
      lv_obj_t* l = ux_label(ch, t, UX_F_SMALL, ux_pal.text); lv_obj_center(l);
      ui->chip[k] = ch; ui->chipL[k] = l; ux_tappable(ch, preset, (void*)(intptr_t)PRESET_MIN[k]);
    }
    CountdownTimer& cd = os_countdown();
    bool timerBusy = cd.running() || cd.remaining(os_millis()) < cd.total();
    ui->tab = os_stopwatch().running() ? 0 : (timerBusy ? 1 : 0);
    if (wantTab >= 0) { ui->tab = wantTab; wantTab = -1; if (ui->tab == 1 && cd.total() == 0) cd.set(5 * 60000); }
    ui->timer = c.timer(tick, 200, nullptr); refresh();
    return ui->page;
  }
  void destroy() override { delete ui; ui = nullptr; }
};
ClockApp inst;

// ── "Timer done" alert: a card over whatever is showing, until stopped (60 s at most) ──
lv_obj_t* alertBox = nullptr; lv_timer_t* alertTimer = nullptr; uint32_t alertAt = 0, alertNotedAt = 0;
void alert_close() {
  if (alertBox && !os_ring_active()) os_alert_stop();        // a reminder still ringing keeps vibrating
  if (alertTimer) { lv_timer_delete(alertTimer); alertTimer = nullptr; }
  if (alertBox) { lv_obj_delete(alertBox); alertBox = nullptr; }
}
void alert_dismiss(void*) { alert_close(); os_haptic(OsHaptic::Tick); }
void alert_pulse(lv_timer_t*) {
  uint32_t now = os_millis();
  if ((uint32_t)(now - alertAt) >= 60000) { alert_close(); return; }
  // An Alarm notice is the kernel's way to light the panel; repeat it so a short screen timeout cannot mute the alert.
  if ((uint32_t)(now - alertNotedAt) >= 4500) { alertNotedAt = now; os_notify(OsNotifyKind::Alarm, "Timer done", "Your countdown has finished"); }
#if defined(OS_HAVE_POWER) || __has_include("os/os_power.h")
  os_power_wake(3);
#endif
}
void alert_open() {
  alert_close();
  // A card, not a full-screen takeover: it stays until stopped but leaves the PIN pad and gestures underneath usable.
  alertBox = lv_obj_create(lv_layer_top()); lv_obj_remove_style_all(alertBox);
  os_overlay_mark_system(alertBox);              // app exit and lock must not dismiss it
  lv_obj_set_size(alertBox, UX_W - 24, 204); lv_obj_set_pos(alertBox, 12, 8);
  lv_obj_set_style_bg_color(alertBox, ux_pal.surface2, 0); lv_obj_set_style_bg_opa(alertBox, LV_OPA_COVER, 0); lv_obj_set_style_radius(alertBox, 28, 0);
  lv_obj_set_style_border_width(alertBox, 2, 0); lv_obj_set_style_border_color(alertBox, ux_pal.accent, 0);
  lv_obj_add_flag(alertBox, LV_OBJ_FLAG_CLICKABLE); lv_obj_remove_flag(alertBox, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_t* t = ux_label(alertBox, "Timer done", UX_F_HEAD, ux_pal.text); lv_obj_align(t, LV_ALIGN_TOP_MID, 0, 52);
  lv_obj_t* b = os_pill_button(alertBox, "Stop", 260, alert_dismiss, nullptr); lv_obj_align(b, LV_ALIGN_BOTTOM_MID, 0, -20);
  alertAt = alertNotedAt = os_millis();
  os_alert_start();                             // vibration only: timers never make a sound
  alertTimer = lv_timer_create(alert_pulse, 1500, nullptr);
#if defined(OS_HAVE_POWER) || __has_include("os/os_power.h")
  os_power_wake(3);
#endif
}
}
WatchApp* os_app_clock() { return &inst; }
void os_clock_request_tab(int tab) { wantTab = tab; }
// UI task (see apps_all.cpp)
void os_clock_on_notify() { if (os_countdown().takeAlert()) alert_open(); }
// Locking the watch (PWR) silences the alert. The first 2 s are exempt: an overdue auto-lock fires as the alert wakes the screen.
void os_clock_dismiss() { alert_close(); }
bool os_clock_alerting() { return alertBox != nullptr; }
void os_clock_on_lock() { if (alertBox && (uint32_t)(os_millis() - alertAt) >= 2000) alert_close(); }
