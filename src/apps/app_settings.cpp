// Settings: device PIN, auto-lock, display, watch face, companion link, about. Vault settings are only reachable
// from inside the Vault app.
#include "os/os_aod.h"
#include "os/shell.h"
#include "os/os_security.h"
#include "os/os_unlock.h"
#include "os/os_storage.h"
#include "os/os_timers.h"
#include "os/ventuno_link.h"
#include "os/task_mirror.h"
#include "os/face_pack.h"
#include "os/os_port.h"
#include "os/os_util.h"
#include "ux_widgets.h"
#include "ux_nav.h"
#include "ux_backend.h"
#include "ux_screens.h"
#include "os/os_hardware.h"
#if defined(OS_HAVE_POWER) || __has_include("os/os_power.h")
#include "os/os_power.h"
#define A9_OS_POWER 1
#endif
#include <stdio.h>
#include <string.h>

__attribute__((weak)) void os_link_forget_bonds() {}       // implemented by the NimBLE binding on device

namespace {
int g_base = 0; char g_old[16] = {0};

// ── change device PIN: Verify old -> SetNew ──
void new_done(bool ok, const char* pin, void*) {
  if (ok) {
    OsPinStatus st = osSecurity.changePin(g_old, pin);
    ux_nav_pop_to(g_base);
    ux_toast(st == OsPinStatus::Ok ? "PIN changed" : "Could not change PIN", st == OsPinStatus::Ok ? UX_TOAST_OK : UX_TOAST_ERROR);
  } else ux_nav_pop_to(g_base);
  os_secure_zero(g_old, sizeof g_old);
}
void old_done(bool ok, const char* pin, void*) {
  if (!ok) { ux_nav_pop_to(g_base); return; }
  os_strlcpy(g_old, sizeof g_old, pin);
  ux_nav_pop_to(g_base);
  ux_nav_push(os_pinpad_page(PinPadMode::SetNew, "New PIN", new_done, nullptr));
}
void change_pin(void*) { g_base = ux_nav_depth(); ux_nav_push(os_pinpad_page(PinPadMode::Verify, "Current PIN", old_done, nullptr)); }

// ── auto-lock chooser ──
void relock_pick(void* c) { os_set_relock_ms((int)(intptr_t)c * 1000); ux_nav_pop(); ux_toast("Saved", UX_TOAST_OK); }
void relock_page(void*) {
  lv_obj_t* p = os_app_page("Lock"); lv_obj_t* b = os_scroll_body(p);
  static const struct { const char* n; int s; } O[] = {{"Immediately", 0}, {"After 30 seconds", 30}, {"After 2 minutes", 120}, {"After 5 minutes", 300}, {"After 15 minutes", 900}};
  int cur = os_relock_ms() / 1000;
  for (auto& o : O) { lv_obj_t* r = os_row(b, o.n, cur == o.s ? "Current" : "", cur == o.s ? UX_I_CHECK : nullptr, ux_pal.ok); ux_tappable(r, relock_pick, (void*)(intptr_t)o.s); }
  ux_nav_push(p);
}

// ── display ──
const uint32_t TIMEOUTS[4] = {5000, 10000, 15000, 30000};
struct DUI { lv_obj_t *chip[4], *aodb, *aod, *flip, *h12, *vib, *bright, *tz; };
DUI* dui = nullptr;                                          // alive while the Display page is

void set_checked(lv_obj_t* o, bool on) { if (on) lv_obj_add_state(o, LV_STATE_CHECKED); else lv_obj_remove_state(o, LV_STATE_CHECKED); }
void display_refresh() {
  if (!dui) return;
  UxBackend& be = ux_backend();
  for (int i = 0; i < 4; i++) {
    bool on = be.screenTimeoutMs() == TIMEOUTS[i];
    lv_color_t fill = on ? ux_pal.accent : ux_pal.surface;
    lv_obj_set_style_bg_color(dui->chip[i], fill, 0); lv_obj_set_style_text_color(lv_obj_get_child(dui->chip[i], 0), os_text_on(fill), 0);
  }
  set_checked(dui->aod, be.aodEnabled()); set_checked(dui->flip, os_flip_wake_enabled());
  set_checked(dui->h12, be.time12h()); set_checked(dui->vib, be.hapticsEnabled());
  int tz = be.tzOffsetMin(), a = tz < 0 ? -tz : tz; char t[24];
  snprintf(t, sizeof t, "UTC%s%d:%02d", tz < 0 ? "-" : "+", a / 60, a % 60); lv_label_set_text(dui->tz, t);
}
void pick_timeout(void* c) {
  uint32_t ms = TIMEOUTS[(intptr_t)c];
  ux_backend().setScreenTimeoutMs(ms);                       // persists (and applies, until os_power takes over)
#ifdef A9_OS_POWER
  os_power_set_timeout_ms(ms);
#endif
  os_haptic(OsHaptic::Tick); display_refresh();
}
// Dragging shows the chosen level on the whole panel; letting go saves it and goes back to the normal brightness.
void aod_bright_cb(lv_event_t* e) {
  lv_obj_t* sl = (lv_obj_t*)lv_event_get_target(e);
  if (lv_event_get_code(e) == LV_EVENT_VALUE_CHANGED) { os_aod_preview_brightness(lv_slider_get_value(sl)); return; }
  os_aod_set_brightness(lv_slider_get_value(sl));              // RELEASED or PRESS_LOST
  ux_backend().setBrightness(ux_backend().brightness());
}
void toggle_aod(void*) {
  bool on = !ux_backend().aodEnabled();
  ux_backend().setAodEnabled(on);
#ifdef A9_OS_POWER
  os_power_set_aod_enabled(on);
#endif
  os_haptic(OsHaptic::Tick); display_refresh();
}
void toggle_flip(void*) { if (!os_set_flip_wake_enabled(!os_flip_wake_enabled())) ux_toast("Could not save", UX_TOAST_ERROR); os_haptic(OsHaptic::Tick); display_refresh(); }
void toggle_12h(void*) { ux_backend().setTime12h(!ux_backend().time12h()); os_haptic(OsHaptic::Tick); display_refresh(); }
void toggle_vib(void*) { ux_backend().setHapticsEnabled(!ux_backend().hapticsEnabled()); os_haptic(OsHaptic::Tick); display_refresh(); }
void tz_step(void* c) { ux_backend().setTzOffsetMin(ux_backend().tzOffsetMin() + (int)(intptr_t)c * 30); os_haptic(OsHaptic::Tick); display_refresh(); }
void bright_cb(lv_event_t* e) { ux_backend().setBrightness(lv_slider_get_value((lv_obj_t*)lv_event_get_target(e))); }

lv_obj_t* switch_row(lv_obj_t* b, const char* title, const char* sub, UxTapFn fn) {
  lv_obj_t* r = os_row(b, title, sub, nullptr, ux_pal.accent);
  lv_obj_t* sw = lv_switch_create(r); lv_obj_set_size(sw, 60, 34); lv_obj_remove_flag(sw, LV_OBJ_FLAG_CLICKABLE);   // the row is the target
  lv_obj_set_style_bg_color(sw, ux_pal.surface2, LV_PART_MAIN);
  lv_obj_set_style_bg_color(sw, ux_pal.accent, (lv_style_selector_t)LV_PART_INDICATOR | LV_STATE_CHECKED);
  ux_tappable(r, fn, nullptr);
  return sw;
}
lv_obj_t* small_key(lv_obj_t* parent, const char* text, int w, UxTapFn fn, intptr_t ctx) {
  lv_obj_t* k = ux_card(parent, w, 52); lv_obj_set_style_pad_all(k, 0, 0);
  lv_obj_center(ux_label(k, text, UX_F_SMALL, ux_pal.text));
  ux_tappable(k, fn, (void*)ctx);
  return k;
}
lv_obj_t* key_row(lv_obj_t* b) {
  lv_obj_t* r = ux_plain(b, 0, 0, UX_W - 40, 52);
  lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW); lv_obj_set_flex_align(r, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  return r;
}
void display_page(void*) {
  lv_obj_t* p = os_app_page("Screen"); lv_obj_t* b = os_scroll_body(p);
  dui = new DUI();                                           // each page frees its own copy when it is deleted
  lv_obj_add_event_cb(p, [](lv_event_t* e) { DUI* d = (DUI*)lv_event_get_user_data(e); if (dui == d) dui = nullptr; delete d; }, LV_EVENT_DELETE, dui);
  ux_label(b, "Brightness", UX_F_CAPTION, ux_pal.text3);
  lv_obj_t* sb = ux_plain(b, 0, 0, UX_W - 40, 48);
  dui->bright = lv_slider_create(sb); lv_obj_set_size(dui->bright, 250, 14); lv_obj_center(dui->bright);   // ends clear of the edge-swipe bands
  lv_obj_set_style_pad_all(dui->bright, 8, LV_PART_KNOB);
  lv_slider_set_range(dui->bright, 8, 255); lv_slider_set_value(dui->bright, ux_backend().brightness(), LV_ANIM_OFF);
  lv_obj_add_event_cb(dui->bright, bright_cb, LV_EVENT_VALUE_CHANGED, nullptr);
  ux_label(b, "Screen timeout", UX_F_CAPTION, ux_pal.text3);
  lv_obj_t* tr = key_row(b);
  static const char* const TN[4] = {"5 s", "10 s", "15 s", "30 s"};
  for (int i = 0; i < 4; i++) dui->chip[i] = small_key(tr, TN[i], 84, pick_timeout, i);
  dui->aod = switch_row(b, "Always-on display", "Dim clock when idle", toggle_aod);
  ux_label(b, "Always-on brightness", UX_F_CAPTION, ux_pal.text3);
  lv_obj_t* ab = ux_plain(b, 0, 0, UX_W - 40, 48);
  dui->aodb = lv_slider_create(ab); lv_obj_set_size(dui->aodb, 250, 14); lv_obj_center(dui->aodb);
  lv_obj_set_style_pad_all(dui->aodb, 8, LV_PART_KNOB);
  lv_slider_set_range(dui->aodb, OS_AOD_BRIGHT_MIN, OS_AOD_BRIGHT_MAX); lv_slider_set_value(dui->aodb, os_aod_brightness(), LV_ANIM_OFF);
  lv_obj_add_event_cb(dui->aodb, aod_bright_cb, LV_EVENT_VALUE_CHANGED, nullptr);
  lv_obj_add_event_cb(dui->aodb, aod_bright_cb, LV_EVENT_RELEASED, nullptr);
  lv_obj_add_event_cb(dui->aodb, aod_bright_cb, LV_EVENT_PRESS_LOST, nullptr);
  dui->flip = switch_row(b, "Flip to wake", "Raise your wrist", toggle_flip);
  dui->h12 = switch_row(b, "12-hour clock", "AM / PM", toggle_12h);
  dui->vib = switch_row(b, "Vibration", "Alerts always vibrate", toggle_vib);
  ux_label(b, "Time zone", UX_F_CAPTION, ux_pal.text3);
  lv_obj_t* zr = key_row(b);
  small_key(zr, "-", 90, tz_step, -1); dui->tz = ux_label(zr, "", UX_F_BODY_B, ux_pal.text); small_key(zr, "+", 90, tz_step, 1);
  display_refresh();
  ux_nav_push(p);
}

// ── face chooser ──
void face_pick(void* c) { intptr_t v = (intptr_t)c; if (v < 100) os_face_select((int)v); else { char n[8][24]; int k = os_face_pack_scan(n, 8); if (v - 100 < k) os_face_pack_use(n[v - 100]); } ux_nav_pop(); ux_toast("Face applies at next lock", UX_TOAST_OK); }
void face_page(void*) {
  lv_obj_t* p = os_app_page("Faces"); lv_obj_t* b = os_scroll_body(p);
  int sel = os_face_selected();
  for (int i = 0; i < face_builtin_count(); i++) { lv_obj_t* r = os_row(b, face_builtin(i).name, "Built-in", sel == i ? UX_I_CHECK : nullptr, ux_pal.ok); ux_tappable(r, face_pick, (void*)(intptr_t)i); }
  char names[8][24]; int k = os_face_pack_scan(names, 8);
  for (int i = 0; i < k; i++) { lv_obj_t* r = os_row(b, names[i], "SD card", nullptr, ux_pal.ok); ux_tappable(r, face_pick, (void*)(intptr_t)(100 + i)); }
  if (!k) { lv_obj_t* l = ux_label(b, "Put face packs in /FACES on the SD card.", UX_F_CAPTION, ux_pal.text3); lv_obj_set_width(l, UX_W - 60); lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0); }
  ux_nav_push(p);
}

// ── companion link ──
void forget_yes() { os_link_forget_bonds(); ux_toast("Paired devices removed", UX_TOAST_OK); }
void forget_tap(void*) { ux_confirm("Forget paired devices?", "The board and your computers must pair again", forget_yes, "FORGET"); }
void resync_tap(void*) { ventunoLink.requestResync(); ventunoLink.requestWidgets(); ux_toast("Sync requested", UX_TOAST_INFO); }
void link_page(void*) {
  lv_obj_t* p = os_app_page("Link"); lv_obj_t* b = os_scroll_body(p);
  char s[64]; snprintf(s, sizeof s, "%s%s", os_link_text(ventunoLink.state()), OS_CFG_LINK_REQUIRE_ENC ? "  -  encrypted" : "  -  NOT encrypted");
  os_row(b, "Status", s, UX_I_BLUETOOTH, ventunoLink.connected() ? ux_pal.ok : ux_pal.text3);
  snprintf(s, sizeof s, "rev %lu  -  %d tasks  -  %d reminders", (unsigned long)taskMirror.rev(), taskMirror.taskCount(), taskMirror.alarmCount()); os_row(b, "Planner", s, UX_I_LIST, ux_pal.accent);
  snprintf(s, sizeof s, "%lu synced  -  %lu rejected", (unsigned long)ventunoLink.statSnapshots(), (unsigned long)ventunoLink.statRejects()); os_row(b, "Transfers", s, UX_I_INFO, ux_pal.text2);
  lv_obj_t* r1 = os_row(b, "Sync now", "Ask the board for fresh data", UX_I_REFRESH, ux_pal.accent); ux_tappable(r1, resync_tap, nullptr);
  lv_obj_t* r2 = os_row(b, "Forget paired devices", "Board AND typing computers", UX_I_TRASH, ux_pal.danger); ux_tappable(r2, forget_tap, nullptr);
  ux_nav_push(p);
}
void about_page(void*) {
  lv_obj_t* p = os_app_page("About"); lv_obj_t* b = os_scroll_body(p); char s[80];
  os_row(b, "WatchOS", "v7.4  -  apps host, link, alarms", UX_I_INFO, ux_pal.accent);
  snprintf(s, sizeof s, "%d registered  -  %lu leak warnings", OsAppHost::count(), (unsigned long)OsAppHost::leakWarnings()); os_row(b, "Apps", s, UX_I_LIST, ux_pal.text2);
  snprintf(s, sizeof s, "%u bytes internal", (unsigned)os_heap_free()); os_row(b, "Free memory", s, UX_I_INFO, ux_pal.text2);
  snprintf(s, sizeof s, "PIN %d digits, PBKDF2 x%d", OS_CFG_PIN_LEN, OS_CFG_PIN_KDF_ITERS); os_row(b, "Security", s, UX_I_SHIELD, ux_pal.ok);
  ux_nav_push(p);
}

void appearance_page(void*) { ux_nav_push(ux_display_settings_page()); }

class SettingsApp : public WatchApp {
public:
  const OsAppInfo& info() const override { static const OsAppInfo i = {"settings", "Settings", UX_I_GEAR, 4, true}; return i; }
  lv_obj_t* create(AppCtx&) override {
    lv_obj_t* p = os_app_page("Setup"); lv_obj_t* b = os_scroll_body(p);
    struct R { const char* t; const char* s; const char* i; UxTapFn f; } rows[] = {
      {"Device PIN", "Change the unlock PIN", UX_I_KEY, change_pin}, {"Auto-lock", "When the screen turns off", UX_I_LOCK, relock_page},
      {"Display", "Brightness, timeout, always-on", UX_I_SLIDERS, display_page},
      {"Theme and clock", "Theme, 12/24 h, vibration, time", UX_I_CLOCK, appearance_page},
      {"Watch face", "Built-in and SD packs", UX_I_SUN, face_page}, {"Companion link", "Board sync and pairing", UX_I_BLUETOOTH, link_page},
      {"About", "Version and diagnostics", UX_I_INFO, about_page}};
    for (auto& r : rows) { lv_obj_t* c = os_row(b, r.t, r.s, r.i, ux_pal.accent); ux_tappable(c, r.f, nullptr); }
#if OS_CFG_UNLOCK_VOICE
    { lv_obj_t* c = os_row(b, "Voice unlock", "Say \"Hi ESP\" after the PIN", UX_I_KEY, ux_pal.accent);
      lv_obj_move_to_index(c, 1);                                    // right under "Device PIN"
      ux_tappable(c, [](void*) { os_voice_settings_open(); }, nullptr); }
#endif
    return p;
  }
  void destroy() override { os_secure_zero(g_old, sizeof g_old); }   // Home during "New PIN" must not leave the old PIN in RAM
};
SettingsApp inst;
}
WatchApp* os_app_settings() { return &inst; }
