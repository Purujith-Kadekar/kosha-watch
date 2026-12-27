// Kernel glue: boot, loop-task service, UI-task tick, lock/home/unlock flows, alarm overlay, notification banners,
// shell gestures. This is the only file that knows how the pieces are sequenced.
#include "os/shell.h"
#include "os/os_events.h"
#include "os/os_security.h"
#include "os/os_unlock.h"
#include "os/os_storage.h"
#include "os/os_time.h"
#include "os/alarm_engine.h"
#include "os/widget_store.h"
#include "os/task_mirror.h"
#include "os/os_port.h"
#include "os/os_util.h"
#include "os/os_timers.h"
#include "os/os_chrome.h"
#include "os/os_hardware.h"
#include "os/music_player.h"
#include "os/face_sheets.h"
#include "ux_widgets.h"
#include "ux_nav.h"
#include "ux_screens.h"
#include "ux_backend.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

void os_register_apps();    // apps/apps_all.cpp

namespace {
OsBootCfg cfg{};
struct NullTransport : VlTransport {
  bool connected() override { return false; } bool notifyAck(const uint8_t*, size_t) override { return false; }
  bool notifyOps(const uint8_t*, size_t) override { return false; } bool notifyVoice(const uint8_t*, size_t) override { return false; }
} nullT;
bool booted = false;
OsMutex* mx = nullptr;

// service -> UI hand-off (guarded by mx)
struct Ring { int32_t id; bool missed; char label[OS_TITLE_MAX]; };
const int RINGS = 8;
Ring ringQ[RINGS]; int ringN = 0;
volatile bool wantLock = false;
volatile int pendingAction = 0;           // 1 = swipe-up
volatile bool wantMicOff = false;         // the panel went dark (set by the loop task)
uint32_t screenOffAt = 0; bool screenOff = false;
volatile int relockCache = -1;                // os_relock_ms() is polled every second: do not read flash each time
uint32_t lastBattAt = 0; bool battLowSent = false;
uint32_t lastAlarmPoll = 0, lastMinute = 0xFFFFFFFF;
uint32_t lastClockSeq = 0;                // widgetStore commits seen (0 = the copy loaded from flash)

// ── what to open after the unlock (the button that was tapped) ──
char unlockTarget[12] = "";
void open_target(const char* id);
void open_target_taken();

// ── alarm overlay ──
lv_obj_t* ringBox = nullptr; uint32_t ringShownAt = 0, ringPulseAt = 0;
char ringLabel[OS_TITLE_MAX] = "";
void ring_close() { if (ringBox) { lv_obj_delete(ringBox); ringBox = nullptr; if (!os_clock_alerting()) os_alert_stop(); } }
void ring_dismiss(void*) { ring_close(); os_haptic(OsHaptic::Tick); }
void ring_open(const char* label) {
  ring_close();
  ringBox = lv_obj_create(lv_layer_top()); lv_obj_remove_style_all(ringBox);
  os_overlay_mark_system(ringBox);
  lv_obj_set_size(ringBox, UX_W, UX_H); lv_obj_set_style_bg_color(ringBox, lv_color_black(), 0); lv_obj_set_style_bg_opa(ringBox, LV_OPA_COVER, 0);
  lv_obj_add_flag(ringBox, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_t* ic = ux_icon(ringBox, UX_I_CLOCK, UX_ICON_L, ux_pal.accent); lv_obj_align(ic, LV_ALIGN_TOP_MID, 0, 70);
  lv_obj_t* t = ux_label(ringBox, "Reminder", UX_F_HEAD, ux_pal.text2); lv_obj_align(t, LV_ALIGN_TOP_MID, 0, 140);
  lv_obj_t* l = ux_label(ringBox, label, UX_F_TITLE, ux_pal.text); lv_obj_set_width(l, UX_W - 60); lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
  lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP); lv_obj_align(l, LV_ALIGN_TOP_MID, 0, 200);
  lv_obj_t* b = os_pill_button(ringBox, "Dismiss", 260, ring_dismiss, nullptr); lv_obj_align(b, LV_ALIGN_BOTTOM_MID, 0, -50);
  ringShownAt = ringPulseAt = os_millis();
  os_strlcpy(ringLabel, sizeof ringLabel, label);
  os_alert_start();                                  // vibration only: reminders never make a sound
  os_display_wake();
}

// ── last notice (feeds the face's notification strip) ──
struct Last { char text[40]; uint32_t at; bool have; } lastNote{"", 0, false};
int g_noteOwner;
void on_voice_evt(const OsEvent& e, void*) {
  if (e.id == OS_EV_VOICE_SENT) os_notify(OsNotifyKind::Voice, "Voice note sent", "The board has it");
  else if (e.id == OS_EV_VOICE_FAILED) os_notify(OsNotifyKind::Warn, "Voice note failed", "It will retry later");
}

// ── notification banners ──
struct Note { OsNotifyKind k; char t[40]; char b[64]; };
Note noteQ[4]; int noteN = 0; lv_obj_t* banner = nullptr; uint32_t bannerAt = 0;
void banner_close() { if (banner) { lv_obj_delete(banner); banner = nullptr; } }
void banner_show(const Note& n) {
  banner_close();
  banner = lv_obj_create(lv_layer_top()); lv_obj_remove_style_all(banner);
  os_overlay_mark_system(banner);
  lv_obj_set_size(banner, UX_W - 40, 84); lv_obj_set_pos(banner, 20, 12);
  lv_obj_set_style_bg_color(banner, ux_pal.surface2, 0); lv_obj_set_style_bg_opa(banner, LV_OPA_COVER, 0); lv_obj_set_style_radius(banner, 24, 0);
  lv_obj_set_style_border_width(banner, 2, 0);
  lv_color_t c = n.k == OsNotifyKind::Warn ? ux_pal.warn : n.k == OsNotifyKind::Alarm ? ux_pal.danger : n.k == OsNotifyKind::Voice ? ux_pal.ok : ux_pal.accent;
  lv_obj_set_style_border_color(banner, c, 0);
  lv_obj_remove_flag(banner, LV_OBJ_FLAG_SCROLLABLE); lv_obj_add_flag(banner, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_t* t = ux_label(banner, n.t, UX_F_BODY_B, ux_pal.text); lv_obj_set_size(t, UX_W - 80, lv_font_get_line_height(UX_F_BODY_B)); lv_label_set_long_mode(t, LV_LABEL_LONG_DOT); lv_obj_set_pos(t, 18, 10);
  lv_obj_t* b = ux_label(banner, n.b, UX_F_CAPTION, ux_pal.text2); lv_obj_set_size(b, UX_W - 80, lv_font_get_line_height(UX_F_CAPTION)); lv_label_set_long_mode(b, LV_LABEL_LONG_DOT); lv_obj_set_pos(b, 18, 48);
  bannerAt = os_millis();
  // Timer and reminder notices make no sound; their vibration is the alert pattern, not this banner.
  if (n.k != OsNotifyKind::Alarm && strcmp(n.t, "Alarm missed") != 0) { os_audio_beep(OsBeep::Ok); os_haptic(OsHaptic::Ok); }
}

// ── shell gesture: swipe up from the bottom edge ──
void shell_touch(int x, int y, bool down, uint32_t t) {
  static bool prev = false; static int x0 = 0, y0 = 0; static uint32_t t0 = 0; static bool armed = false;
  if (down && !prev) {
    x0 = x; y0 = y; t0 = t;
    int band = OsAppHost::foreground() >= 0 ? 30 : 150;         // inside an app only the very edge: lists must still scroll
    if (os_sheet_is_open()) band = 30;                          // a sheet's list must still scroll
    armed = y >= UX_H - band && !ux_panel_is_open() && !ringBox;   // an alarm must be answered first
  } else if (!down && prev && armed) {
    // `x`/`y` hold the last position on release in this driver (see ux_nav_touch_feed)
    int dy = y0 - y, dx = x > x0 ? x - x0 : x0 - x;
    if (dy > 90 && dx < 100 && (uint32_t)(t - t0) < 800) pendingAction = 1;
    armed = false;
  }
  prev = down;
}

void open_target(const char* id) {
  if (!strcmp(id, "clock-timer")) { os_clock_request_tab(1); id = "clock"; }
  int i = OsAppHost::find(id);
  if (i < 0 || !OsAppHost::launch(i)) ux_toast("Cannot open app", UX_TOAST_ERROR);
}
// Straight to the app the user asked for, over the face (no detour through the launcher).
void open_target_taken() {
  char id[sizeof unlockTarget]; os_strlcpy(id, sizeof id, unlockTarget); unlockTarget[0] = 0;
  ux_nav_pop_to(1);                             // the PIN pad / voice page
  open_target(id);
}
void unlock_done(bool ok, const char*, void*) {
  if (!ok) { unlockTarget[0] = 0; ux_nav_pop(); return; }
  if (unlockChain.step() == OsUnlockStep::Voice) {          // PIN accepted, voice step next: still locked
    ux_nav_pop_to(1);
    ux_nav_push(os_voice_unlock_page(unlock_done));
    return;
  }
  if (!osSecurity.unlocked()) return;
  if (cfg.hooks.keepAwake) cfg.hooks.keepAwake();
  ux_nav_set_floor(1);                          // the face stays below as a shell page
  if (unlockTarget[0]) { open_target_taken(); return; }
  ux_nav_unlock_to(os_launcher_page());
}
void setup_done(bool ok, const char* pin, void*) {
  if (!ok) { ux_nav_pop(); return; }
  if (osSecurity.setInitialPin(pin) != OsPinStatus::Ok) { ux_toast("Could not save PIN", UX_TOAST_ERROR); ux_nav_pop(); return; }
  osSecurity.markUnlocked();
  ux_toast("PIN set", UX_TOAST_OK);
  ux_nav_set_floor(1);
  if (unlockTarget[0]) { open_target_taken(); return; }
  ux_nav_unlock_to(os_launcher_page());
}
}

MicSource* os_shell_mic() { return cfg.mic; }
bool os_face_visible() { return cfg.hooks.faceVisible ? cfg.hooks.faceVisible() : true; }
bool os_on_face() { return ux_nav_depth() == 1 && OsAppHost::foreground() < 0; }
int  os_relock_ms() { if (relockCache < 0) relockCache = (int)os_kv_get_u32("os", "relock", OS_CFG_RELOCK_MS); return relockCache; }
void os_set_relock_ms(int ms) { os_kv_set_u32("os", "relock", (uint32_t)ms); relockCache = ms; }

bool os_last_notice(char* out, size_t cap, uint32_t* ageSec) {
  if (!mx) return false;
  OsLock l(mx);
  if (!lastNote.have) return false;
  os_strlcpy(out, cap, lastNote.text); if (ageSec) *ageSec = (os_millis() - lastNote.at) / 1000; return true;
}

void os_notify(OsNotifyKind k, const char* title, const char* body) {
  if (!mx) return;
  OsLock l(mx);
  if (noteN >= 4) { memmove(&noteQ[0], &noteQ[1], sizeof(Note) * 3); noteN = 3; }
  Note& n = noteQ[noteN++]; n.k = k; os_strlcpy(n.t, sizeof n.t, title ? title : ""); os_strlcpy(n.b, sizeof n.b, body ? body : "");
  os_strlcpy(lastNote.text, sizeof lastNote.text, n.t); lastNote.at = os_millis(); lastNote.have = true;
  os_events_post(OS_EV_NOTIFY, (int32_t)k);
}

void os_boot(const OsBootCfg& c) {
  cfg = c; mx = os_mutex_new(); relockCache = -1;
  os_hardware_set_hooks(c.hooks.wakeScreen, c.hooks.keepAwake);
  osSecurity.begin();
  unlockChain.setVoiceEngine(c.voiceEngine); unlockChain.setSpeakerVerifier(c.speaker);
#if OS_CFG_UNLOCK_VOICE
  osRecovery.begin();
#endif
  alarmEngine.load();
  ventunoLink.begin(cfg.linkTransport ? cfg.linkTransport : &nullT, cfg.fwVersion ? cfg.fwVersion : "dev");
  voiceNotes.begin(&ventunoLink, cfg.mic);
  os_register_apps();
  os_events_subscribe(on_voice_evt, &g_noteOwner, os_ev_bit(OS_EV_VOICE_SENT) | os_ev_bit(OS_EV_VOICE_FAILED));
  os_time_set_tz_minutes(ux_backend().tzOffsetMin());
  ux_nav_set_pop_hook(OsAppHost::onPagePopped);
  ux_nav_extra_touch = shell_touch;
  lv_obj_t* scr = lv_screen_active();
  lv_obj_set_style_bg_color(scr, lv_color_black(), 0); lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0); lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
  ux_nav_init(); ux_panel_init();
  os_overlays_baseline();                           // panel + AOD layer are permanent system overlays
  lv_timer_create([](lv_timer_t*) { ux_status_refresh(); }, 1000, nullptr);
  ux_nav_set_root(os_face_page());
  booted = true;
  os_logf("[os] boot: security=%s apps=%d", osSecurity.pinSet() ? "PIN set" : "first run", OsAppHost::count());
}

void os_service() {
  if (!booted) return;
  ventunoLink.service();
  voiceNotes.service();
  uint32_t now = os_millis();
  if ((uint32_t)(now - lastAlarmPoll) >= 1000) {
    lastAlarmPoll = now;
    int64_t ls = os_time_local_seconds();
    OsAlarmDecision d[4]; int n = alarmEngine.poll(ls, d, 4);
    for (int i = 0; i < n; i++) {
      { OsLock l(mx); if (ringN >= RINGS) os_logf("[os] alarm queue full"); else { ringQ[ringN].id = d[i].alarmId; ringQ[ringN].missed = d[i].missed; os_strlcpy(ringQ[ringN].label, sizeof ringQ[ringN].label, d[i].label); ringN++; } }
      os_events_post(OS_EV_ALARM_RING, d[i].alarmId, d[i].missed ? 1 : 0);
      if (d[i].repeat != OsRepeat::Once) ventunoLink.requestResync();        // ask the board for the new `next`
    }
    taskMirror.rollReminders(ls);
    if (ls > 0) {
      uint32_t minute = (uint32_t)(ls / 60);
      if (minute != lastMinute) { lastMinute = minute; os_events_post(OS_EV_MINUTE_TICK, (int32_t)(minute % 1440)); }
    }
    // board clock sync (only a bonded board can write this characteristic)
    OsWidgets w = widgetStore.get();
    if (w.have && w.seq != lastClockSeq) {
      lastClockSeq = w.seq;
      if (w.boardClockLocal > 0 && cfg.hooks.writeUtc) {
        int64_t drift = w.boardClockLocal - os_time_local_seconds();
        if (!os_time_valid() || drift > 90 || drift < -90) { cfg.hooks.writeUtc(w.boardClockLocal - (int64_t)os_time_tz_minutes() * 60); os_logf("[os] clock synced from board (drift %lds)", (long)drift); os_events_post(OS_EV_SETTINGS_CHANGED); }
      }
    }
    // relock after the screen has been off long enough
    if (screenOff && osSecurity.unlocked() && ux_backend().mode() == UxMode::BLE &&      // never under a live Dashboard/AP session
        (uint32_t)(now - screenOffAt) >= (uint32_t)os_relock_ms()) wantLock = true;
  }
}

void os_screen_event(bool on) {
  if (on) {
    if (screenOff && osSecurity.unlocked() && ux_backend().mode() == UxMode::BLE && (uint32_t)(os_millis() - screenOffAt) >= (uint32_t)os_relock_ms()) wantLock = true;
    screenOff = false;
  } else { screenOff = true; screenOffAt = os_millis(); wantMicOff = true; }
}

void os_clock_dismiss();                     // apps/app_clock.cpp
void os_alerts_dismiss() { os_voice_cancel(); ring_close(); os_clock_dismiss(); }   // the PWR key
bool os_ring_active() { return ringBox != nullptr; }
const char* os_ring_label() { return ringBox ? ringLabel : nullptr; }

void os_lock_device(bool animate) {
  unlockTarget[0] = 0;
  os_sheet_close();
  os_voice_cancel();
  OsAppHost::stopForeground();
  os_overlays_dismiss_app();
  ux_nav_pop_to(ux_nav_depth());                    // cancels a running page transition before pages are deleted
  ux_nav_set_floor(0); ux_panel_reset(); ring_close();
  unlockChain.abort();
  ux_backend().lockVault();
  osSecurity.lockNow();
  lv_obj_t* face = os_face_page();
  if (animate) ux_nav_lock_to(face); else ux_nav_set_root(face);
}

void os_home() {
  if (OsAppHost::foreground() >= 0) {
    int fl = ux_nav_floor();
    OsAppHost::stopForeground();
    ux_panel_reset();
    ux_nav_pop_to(fl < 1 ? 1 : fl);
  } else if (ux_nav_depth() > 1 && osSecurity.unlocked()) {
    ux_nav_pop_to(1);
  }
}

void os_open_launcher() { if (!osSecurity.unlocked() || ux_nav_depth() != 1) return; ux_nav_set_floor(1); ux_nav_push(os_launcher_page()); }

void os_open_after_unlock(const char* id) {
  if (!id || !id[0]) return;
  if (osSecurity.unlocked()) { if (os_on_face()) { os_sheet_close(); open_target(id); } return; }
  os_begin_unlock();
  if (ux_nav_depth() > 1) os_strlcpy(unlockTarget, sizeof unlockTarget, id);      // only if a pad really opened
}

void os_begin_unlock() {
  if (ux_nav_depth() != 1 || osSecurity.unlocked()) return;
  unlockTarget[0] = 0;                              // any other way in (double tap, swipe, BOOT) lands on the launcher
  os_sheet_close();
  if (!osSecurity.pinSet()) { ux_nav_push(os_pinpad_page(PinPadMode::SetNew, "New PIN", setup_done, nullptr)); return; }
  unlockChain.begin();
  if (unlockChain.step() == OsUnlockStep::Pin) ux_nav_push(os_pinpad_page(PinPadMode::Unlock, "Enter PIN", unlock_done, nullptr));
}

void os_ui_tick() {
  if (!booted) return;
  os_events_pump();
  os_timers_service();                              // here, not on the loop task: the Clock app changes the timer under the same lock
  uint32_t now = os_millis();
  OsAppHost::service(now);
  os_chrome_update();
  if (!lastBattAt || (uint32_t)(now - lastBattAt) >= 5000) {
    lastBattAt = now ? now : 1;
    OsBattery b = os_battery();
    if (!b.charging && b.percent > 0 && b.percent <= 15) { if (!battLowSent) battLowSent = os_events_post(OS_EV_BATTERY_LOW, b.percent); }
    else if (b.charging || b.percent >= 20) battLowSent = false;
  }
  if (wantLock) { wantLock = false; if (osSecurity.unlocked()) os_lock_device(false); }
  // cancelled (cross, back swipe, voice cancel): the face is the root again and still locked -> forget the target
  if (unlockTarget[0] && os_on_face() && !osSecurity.unlocked()) unlockTarget[0] = 0;
  if (pendingAction) {
    pendingAction = 0;
    if (cfg.hooks.keepAwake) cfg.hooks.keepAwake();
    if (os_sheet_close()) {}                        // swipe up closes the tasks / timer sheet, nothing more
    else if (OsAppHost::foreground() >= 0) os_home();
    else if (ux_nav_depth() > 1 && osSecurity.unlocked()) os_home();
    else if (os_on_face()) { if (osSecurity.unlocked()) os_open_launcher(); else os_begin_unlock(); }
  }
  // alarms: ring overlay for on-time rings, banner for missed ones
  Ring r; bool have = false;
  { OsLock l(mx); if (ringN && (ringQ[0].missed || !ringBox)) { r = ringQ[0]; memmove(&ringQ[0], &ringQ[1], sizeof(Ring) * (ringN - 1)); ringN--; have = true; } }
  if (have) {
    if (r.missed) { char b[64]; snprintf(b, sizeof b, "Missed: %s", r.label); os_notify(OsNotifyKind::Warn, "Alarm missed", b); os_alert_once(); }
    else ring_open(r.label);
  }
  if (ringBox) {
    if ((uint32_t)(now - ringPulseAt) >= 1500) { ringPulseAt = now; os_display_wake(); }      // the vibration repeats by itself
    if ((uint32_t)(now - ringShownAt) >= 60000) ring_close();               // an unattended alarm stops after a minute
  }
  // voice unlock: screen sleep and ringing alarms stop the microphone and leave the watch locked
  if (wantMicOff) { wantMicOff = false; os_voice_cancel(); unlockTarget[0] = 0; }      // screen timed out: forget the target
  if ((ringBox || os_clock_alerting()) && os_voice_mic_active()) os_voice_cancel(false);
  musicPlayer.setHold(MUSIC_HOLD_ALERT, ringBox != nullptr || os_clock_alerting());   // alarm / timer pause the music
  unlockChain.tick(now);
  if (os_voice_mic_active() && cfg.hooks.keepAwake) cfg.hooks.keepAwake();    // the 8 s window outlasts a 5 s screen timeout
  // banners
  if (banner && (uint32_t)(now - bannerAt) >= 4000) banner_close();
  if (!banner) {
    Note n; bool got = false;
    { OsLock l(mx); if (noteN) { n = noteQ[0]; memmove(&noteQ[0], &noteQ[1], sizeof(Note) * (noteN - 1)); noteN--; got = true; } }
    if (got) { banner_show(n); if (cfg.hooks.wakeScreen && n.k == OsNotifyKind::Alarm) cfg.hooks.wakeScreen(); }
  }
}
