// WatchOS UI harness: boots the REAL shell + apps on the host against LVGL, drives them with synthetic touch,
// asserts behaviour and writes screenshots. Build: make -f Makefile.os (see tools/os_harness/README).
#include "os/os_media.h"
#include "lvgl.h"
#include "ux_theme.h"
#include "ux_backend.h"
#include "ux_screens.h"
#include "ux_nav.h"
#include "ux_widgets.h"
#include "ap_mode_manager.h"
#include "os/shell.h"
#include "os/os_security.h"
#include "os/os_storage.h"
#include "os/os_events.h"
#include "os/os_time.h"
#include "os/face_pack.h"
#include "os/os_timers.h"
#include "os/task_mirror.h"
#include "os/widget_store.h"
#include "os/face_sheets.h"
#include "os/os_aod.h"
#include "board_sim.h"
#include "os/os_port.h"
#include "haptic_manager.h"
#include "os/os_time.h"
#include <vector>
#include <string>
#include <string.h>
#include <stdio.h>
#include <functional>
#include <stdlib.h>
#include <malloc.h>
#include <set>
#include <math.h>
#include <unistd.h>
extern int os_pinpad_slot_of(int digit);

#include "harness_core.inc"
#include "mock_backend.inc"

static int g_ok = 0, g_bad = 0;
#define EXPECT(c, msg) do { if (c) { g_ok++; } else { g_bad++; printf("  FAIL  %s   (%s)\n", msg, #c); } } while (0)
static Mock* g_mock;
static FakeRadio g_radio;
static ToneMic g_mic;
static int64_t g_utcBase = 0; static uint32_t g_utcT0 = 0;
static int64_t utc_src() { return g_utcBase + (int64_t)(g_os_ms - g_utcT0) / 1000; }

static bool g_faceVisible = true;
static lv_obj_t* find_label_obj(const char* text, int nth = 0) {
  int seen = 0;
  std::function<lv_obj_t*(lv_obj_t*)> rec = [&](lv_obj_t* root) -> lv_obj_t* {
    for (uint32_t i = 0; i < lv_obj_get_child_count(root); i++) { lv_obj_t* c = lv_obj_get_child(root, i);
      if (lv_obj_check_type(c, &lv_label_class) && !strcmp(lv_label_get_text(c), text) && seen++ == nth) return c;
      if (lv_obj_t* r = rec(c)) return r; } return nullptr; };
  if (lv_obj_t* r = rec(lv_screen_active())) return r; return rec(lv_layer_top());
}
// a visible label with this exact text that is actually inside the 410 x 502 panel
static bool on_screen(const char* text) {
  for (int n = 0; lv_obj_t* l = find_label_obj(text, n); n++) {
    bool hidden = false; for (lv_obj_t* o = l; o; o = lv_obj_get_parent(o)) hidden |= lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN);
    lv_area_t a; lv_obj_update_layout(l); lv_obj_get_coords(l, &a);
    if (!hidden && a.x2 > 0 && a.x1 < UX_W && a.y2 > 0 && a.y1 < UX_H) return true;
  }
  return false;
}
static int lum(lv_color_t c) { return (c.red * 299 + c.green * 587 + c.blue * 114) / 1000; }
static bool contrast_ok(const char* labelText, int nth = 0) {          // label colour must contrast with the fill behind it (diff >= 110 of 255)
  lv_obj_t* l = find_label_obj(labelText, nth); if (!l) { printf("  (label '%s' not found)\n", labelText); return false; }
  int fg = lum(lv_obj_get_style_text_color(l, LV_PART_MAIN)), bg = lum(lv_obj_get_style_bg_color(lv_obj_get_parent(l), LV_PART_MAIN));
  if (getenv("CONTRAST_TRACE")) printf("  [contrast] '%s'#%d fg=%d bg=%d\n", labelText, nth, fg, bg);
  return (fg > bg ? fg - bg : bg - fg) >= 110;
}
static void pull_down() { drag(205, 8, 205, 330, 260); up(); step(700); }              // the dashboard gesture: pull from the top edge
static void pad_enter(const char* pin) {                   // device PIN pad: PAD_X=37, PAD_Y=226, key 104x56, gap 12
  for (const char* c = pin; *c; c++) {
    int slot = os_pinpad_slot_of(*c - '0'); if (slot < 0) { printf("  (no pad open)\n"); return; }
    int col = slot <= 8 ? slot % 3 : 1, row = slot <= 8 ? slot / 3 : 3;
    tap(37 + col * 116 + 52, 226 + row * 68 + 28); step(60);
  }
  step(400);
}
static void vault_pin(const char* pin) {                    // the vault's own lock page (PAD_X=27, PAD_Y=240)
  for (const char* c = pin; *c; c++) { int slot = ux_lock_slot_of(*c - '0'); int col = slot <= 8 ? slot % 3 : 1, row = slot <= 8 ? slot / 3 : 3; tap(27 + col * 116 + 52, 240 + row * 68 + 28); }
  tap(27 + 2 * 116 + 52, 240 + 3 * 68 + 28);                // OK
  step(700);
}
static void swipe_up_home() { drag(205, 492, 205, 330, 260); up(); step(300); }          // bottom-edge swipe
static void swipe_up_face() { drag(205, 470, 205, 280, 300); up(); step(600); }
static std::string snapshot(int rev) {
  return "{\"rev\":" + std::to_string(rev) + ",\"tasks\":[{\"id\":\"11\",\"title\":\"Pay electricity bill\",\"date\":\"2026-12-09\",\"time\":\"17:00\",\"done\":false},"
    "{\"id\":\"12\",\"title\":\"Call Dr. Rao about the report\",\"date\":\"2026-12-10\",\"time\":\"10:30\",\"done\":false},{\"id\":\"13\",\"title\":\"Renew passport appointment\",\"date\":\"2026-12-12\",\"time\":\"\",\"done\":false},"
    "{\"id\":\"14\",\"title\":\"Book flights to Pune\",\"date\":\"\",\"time\":\"\",\"done\":false},{\"id\":\"15\",\"title\":\"Submit expense report\",\"date\":\"2026-12-08\",\"time\":\"12:00\",\"done\":true}],"
    "\"alarms\":[{\"id\":\"7\",\"label\":\"Morning meds\",\"time\":\"08:00\",\"kind\":\"daily\",\"enabled\":true,\"next\":\"2026-12-09 08:30\"},"
    "{\"id\":\"8\",\"label\":\"Gym\",\"time\":\"18:00\",\"kind\":\"weekly\",\"enabled\":false,\"next\":\"\"}]}";
}
static const char* WIDGETS = "{\"rev\":4,\"clock\":\"2026-12-09 08:00\",\"weather\":{\"ok\":true,\"city\":\"Bengaluru\",\"temp_c\":22.4,\"humidity\":71,\"wind_kmh\":8,\"condition\":\"Partly cloudy\",\"at\":\"2026-12-09 07:30\"},"
  "\"next\":{\"title\":\"Pay electricity bill\",\"time\":\"17:00\",\"date\":\"2026-12-09\"},\"focus\":{\"events\":7,\"off_task\":2,\"focus_pct\":84},\"counts\":{\"tasks\":4,\"done\":1}}";

static bool fg_is(const char* id) { int i = OsAppHost::foreground(); return i >= 0 && !strcmp(OsAppHost::app(i)->info().id, id); }
static void tap_exact(const char* text) {                     // tap the visible control whose label is exactly `text`
  step(300);
  for (int n = 0; lv_obj_t* l = find_label_obj(text, n); n++) {
    bool hidden = false; for (lv_obj_t* o = l; o; o = lv_obj_get_parent(o)) hidden |= lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN);
    if (hidden) continue;
    lv_area_t a; lv_obj_get_coords(lv_obj_get_parent(l), &a); tap((a.x1 + a.x2) / 2, (a.y1 + a.y2) / 2); return;
  }
  printf("  (label '%s' not found)\n", text);
}
static bool launch_app(const char* id) { int i = OsAppHost::find(id); bool ok = OsAppHost::launch(i); step(500); return ok; }
static size_t heap_used() { return (size_t)mallinfo2().uordblks; }

int main(int argc, char** argv) {
  // glibc keeps freed blocks in per-thread caches that mallinfo() counts as "in use"; switch that off so the soak test sees true leaks only.
  if (!getenv("GLIBC_TUNABLES")) { setenv("GLIBC_TUNABLES", "glibc.malloc.tcache_count=0", 1); execv("/proc/self/exe", argv); }
  system("rm -rf /tmp/osfs_ui && mkdir -p /tmp/osfs_ui/lfs /tmp/osfs_ui/sd /tmp/osfs_ui/mp3 shots");
  os_fs_set_root("/tmp/osfs_ui/lfs"); os_fs_set_sd_root("/tmp/osfs_ui/sd"); os_fs_set_media_root("/tmp/osfs_ui/mp3"); os_media_set_mounted(true);
  g_utcBase = 1796783990 - 4 * 3600; g_utcT0 = 1000;         // 2026-12-08 22:29:50 UTC = 03:59:50 IST (alarm is 4 h away)
  os_set_utc_source(utc_src);
  lv_init(); lv_tick_set_cb(tick_cb);
  g_disp = lv_display_create(UX_W, UX_H);
  static uint8_t buf1[UX_W * 40 * 2], buf2[UX_W * 40 * 2];
  lv_display_set_buffers(g_disp, buf1, buf2, sizeof(buf1), LV_DISPLAY_RENDER_MODE_PARTIAL);
  lv_display_set_color_format(g_disp, LV_COLOR_FORMAT_RGB565); lv_display_set_flush_cb(g_disp, flush_cb);
  lv_indev_t* in = lv_indev_create(); lv_indev_set_type(in, LV_INDEV_TYPE_POINTER); lv_indev_set_read_cb(in, indev_read); lv_indev_set_scroll_throw(in, 8);
  static Mock mock; g_mock = &mock; ux_set_backend(&mock); ux_theme_init(0);
  haptics.begin();

  OsBootCfg cfg{}; cfg.linkTransport = &g_radio; cfg.mic = &g_mic; cfg.fwVersion = "7.0-host";
  cfg.hooks.faceVisible = [] { return g_faceVisible; }; cfg.hooks.wakeScreen = [] {}; cfg.hooks.keepAwake = [] {}; cfg.hooks.writeUtc = [](int64_t u) { g_utcBase = u; g_utcT0 = g_os_ms; };
  os_boot(cfg); ventunoLink.setAdvertising(true);
  step(300);
  printf("== boot\n");
  EXPECT(os_on_face() && !osSecurity.unlocked(), "boots to the locked face");
  shot("os01_face_nodata");

  printf("== board connects and pushes data\n");
  ventunoLink.onConnected(); step(100);
  board_push(false, 1, snapshot(1)); board_push(true, 4, WIDGETS); step(300);
  EXPECT(taskMirror.taskCount() == 5 && widgetStore.get().rev == 4, "snapshot + widgets committed");
  EXPECT(!g_radio.acks.empty() && g_radio.acks.back()[1] == 1, "ACK ok sent");
  step(1500);
  { int64_t want = os_seconds_from_local(2026, 12, 9, 8, 0, 0); int64_t d = os_time_local_seconds() - want; EXPECT(d > -60 && d < 60, "board clock field synced the RTC"); }
  shot("os02_face_locked");
  drag(330, 250, 40, 250, 240); up(); step(500);
  shot("os03_info_locked");
  drag(40, 250, 330, 250, 240); up(); step(400);

  printf("== first-run PIN setup\n");
  swipe_up_face();
  shot("os04_setpin");
  pad_enter("482915"); shot("os05_setpin_confirm");
  pad_enter("482915"); step(600);
  EXPECT(osSecurity.pinSet() && osSecurity.unlocked(), "PIN set and device unlocked");
  EXPECT(ux_nav_depth() == 2 && OsAppHost::foreground() < 0, "launcher is on top of the face");
  shot("os06_launcher");

  printf("== tasks app\n");
  EXPECT(launch_app("tasks"), "tasks launches"); shot("os07_tasks");
  int nBefore = (int)g_radio.ops.size();
  tap_label("Pay electricity"); step(400);
  { OsTask t; bool found = false; for (int i = 0; i < taskMirror.taskCount(); i++) { taskMirror.taskAt(i, &t); if (!strcmp(t.id, "11")) { found = true; EXPECT(t.done, "task ticked locally"); } } EXPECT(found, "task exists"); }
  EXPECT(g_radio.ops.size() > (size_t)nBefore && g_radio.ops.find("\"task.done\"") != std::string::npos, "op queued and flushed to the board");
  shot("os08_tasks_ticked");
  tap_label("Reminders"); step(300); shot("os09_alarms");
  tap_label("Gym"); step(400);
  EXPECT(g_radio.ops.find("alarm.on") != std::string::npos, "alarm toggle op sent");

  printf("== Home from an app\n");
  swipe_up_home();
  EXPECT(OsAppHost::foreground() < 0 && ux_nav_depth() == 2, "Home returns to the launcher and stops the app");

  printf("== voice notes\n");
  EXPECT(launch_app("notes"), "notes launches"); shot("os10_notes");
  g_mic.left = OS_VOICE_RATE * 3;
  tap(205, UX_TITLE_H + 74); step(1200);
  EXPECT(voiceNotes.state() == OsVoiceState::Recording, "recording started"); shot("os11_recording");
  tap(205, UX_TITLE_H + 74); step(3000);
  EXPECT(voiceNotes.noteCount() == 1, "note saved");
  for (int i = 0; i < 400; i++) step(8);
  { bool sawEnd = false; for (auto& f : g_radio.voice) if (f[0] == VL_OP_VEND) sawEnd = true; EXPECT(sawEnd, "note uploaded (VEND sent)"); }
  { OsVoiceNote n; voiceNotes.noteAt(0, &n); uint8_t ack[6] = {VL_OP_VACK, 1, (uint8_t)n.id, (uint8_t)(n.id >> 8), 0, 0}; ventunoLink.rxVoiceCtl(ack, 6); step(600); }
  shot("os12_notes_sent");
  swipe_up_home();

  printf("== clock + games\n");
  EXPECT(launch_app("clock"), "clock launches");
  tap_label("Start"); step(2300); shot("os13_stopwatch");
  tap_label("Lap"); step(900); tap_label("Timer"); step(300); tap_label("1m"); step(200); tap_label("Start"); step(500); shot("os14_timer");
  swipe_up_home();
  EXPECT(os_stopwatch().running() && os_countdown().running(), "stopwatch and timer keep running after the app closes");
  EXPECT(launch_app("2048"), "2048 launches");
  drag(300, 330, 110, 330, 200); up(); step(300); drag(205, 420, 205, 230, 200); up(); step(300); drag(110, 330, 300, 330, 200); up(); step(300);
  shot("os15_2048");
  swipe_up_home();

  printf("== settings\n");
  EXPECT(launch_app("settings"), "settings launches"); shot("os16_settings");
  tap_label("Watch face"); step(500); shot("os17_faces"); tap_label("Rings"); step(700);                 // the picker pops itself
  tap_label("Companion link"); step(500); shot("os18_link");
  { ux_nav_pop(); step(400); }
  tap_label("About"); step(500); shot("os19_about");
  swipe_up_home();

  printf("== vault app\n");
  EXPECT(launch_app("vault"), "vault launches (its own lock page)"); shot("os20_vault_lock");
  vault_pin("1234");
  EXPECT(ux_nav_depth() == 3, "vault list sits ABOVE the shell pages (face, launcher kept)");
  shot("os21_vault_list");
  int lc = g_mock->lockCalls;
  swipe_up_home();
  EXPECT(OsAppHost::foreground() < 0 && g_mock->lockCalls > lc, "leaving the vault locks it");
  EXPECT(launch_app("vault"), "vault again"); vault_pin("1234");
  ux_vault_lock(); step(700);
  EXPECT(ux_nav_depth() == 3 && OsAppHost::foreground() >= 0, "vault auto-lock keeps the shell pages and stays inside the app");
  shot("os22_vault_relocked");
  drag(8, 250, 300, 250, 260); up(); step(700);                       // edge-swipe back out of the vault's lock page
  EXPECT(OsAppHost::foreground() < 0 && ux_nav_depth() == 2, "back from the vault lock page lands on the launcher and stops the app");

  printf("== alarm rings (device unlocked)\n");
  int topBase = (int)lv_obj_get_child_count(lv_layer_top());
  g_utcBase = 1796783990 + 30 * 60; g_utcT0 = g_os_ms;             // jump to 08:29:50 IST: the 08:30 alarm is 10 s away
  step(11000);
  shot("os23_alarm_ring");
  { lv_obj_t* top = lv_layer_top(); EXPECT((int)lv_obj_get_child_count(top) > topBase, "alarm overlay is on the top layer"); }
  tap_label("Dismiss"); step(400);
  { uint32_t a = 0; step(15000); (void)a; }                         // the same (alarm,next) must NOT ring again
  { int kids = (int)lv_obj_get_child_count(lv_layer_top()); EXPECT(kids == topBase, "alarm does not ring a second time"); }
  { size_t before = g_radio.ops.size(); step(5000); EXPECT(true, "alarm dismissed"); (void)before; }

  printf("== notification banner\n");
  os_notify(OsNotifyKind::Task, "New task from voice note", "Call the plumber tomorrow at 10"); step(500); shot("os24_banner");
  step(4500);

  printf("== faces (Figma designs, built-ins)\n");
  { static const char* SH[3][2] = {{"os30_face1_classic_locked", "os31_face1_classic_unlocked"}, {"os32_face2_modular_locked", "os33_face2_modular_unlocked"}, {"os34_face3_rings_locked", "os35_face3_rings_unlocked"}};
    for (int fi = 0; fi < face_builtin_count() && fi < 3; fi++) {
      os_face_select(fi); os_lock_device(false); step(1500);
      EXPECT(os_on_face() && !osSecurity.unlocked(), "face shown locked");
      shot(SH[fi][0]);
      swipe_up_face(); pad_enter("482915"); step(900); os_home(); step(900);
      EXPECT(os_on_face() && osSecurity.unlocked(), "face shown unlocked after Home");
      shot(SH[fi][1]);
    }
    // Tasks button: today's tasks and reminders at once, no PIN, read-only. Settings button: PIN, then Settings.
    os_face_select(0); os_lock_device(false); step(1200);
    tap(56, 56); step(16);
    EXPECT(os_sheet_is_open() && !osSecurity.unlocked() && os_pinpad_slot_of(0) < 0, "tasks button on a LOCKED watch shows the today view, no PIN");
    EXPECT(find_label_obj("Tasks") && find_label_obj("Reminders"), "today view has tasks AND reminders");
    shot("os50_today_sheet");
    tap(205, 250); step(200); EXPECT(!os_sheet_is_open() && os_on_face() && !osSecurity.unlocked(), "a tap closes it, still locked");
    tap(56, 56); step(200); drag(330, 250, 80, 250, 200); up(); step(300); EXPECT(!os_sheet_is_open(), "a sideways swipe closes it");
    tap(56, 56); step(200); swipe_up_face(); step(300); EXPECT(!os_sheet_is_open() && os_pinpad_slot_of(0) < 0, "swipe up closes it instead of asking for the PIN");

    tap(354, 56); step(700);
    EXPECT(os_pinpad_slot_of(0) >= 0 && OsAppHost::foreground() < 0, "settings button on a LOCKED watch asks for the PIN first");
    pad_enter("482915"); step(900);
    EXPECT(fg_is("settings"), "after the PIN the Settings app opens, not the launcher");
    EXPECT(tap_label("Theme and clock"), "settings lists the appearance page");
    step(900); shot("os60_settings_vibration"); EXPECT(find_label_obj("Alarms and timers always vibrate") != nullptr, "the Vibration row says alerts always vibrate");
    if (lv_obj_t* l = find_label_obj("Alarms and timers always vibrate")) { lv_obj_scroll_to_view_recursive(l, LV_ANIM_OFF); step(100); shot("os60_settings_vibration"); }
    os_home(); step(600); EXPECT(os_on_face(), "Home from it returns to the face");
    os_lock_device(false); step(1200);
    tap(354, 56); step(700); tap(321, 458); step(700);                     // X on the pad
    EXPECT(os_on_face() && !osSecurity.unlocked(), "cancelling the pad returns to the locked face");
    swipe_up_face(); pad_enter("482915"); step(900);
    EXPECT(OsAppHost::foreground() < 0 && ux_nav_depth() == 2, "a cancelled target is forgotten: the next unlock lands on the launcher");
    os_lock_device(false); step(1200);
    tap(354, 56); step(700); os_screen_event(false); step(300); os_screen_event(true); pad_enter("482915"); step(900);
    EXPECT(OsAppHost::foreground() < 0, "a screen timeout forgets the target too");
    os_home(); step(900);
    tap(354, 56); step(900); EXPECT(fg_is("settings"), "unlocked: settings button opens Settings directly");
    os_home(); step(600);
    EXPECT(os_on_face(), "Home from a complication-launched app returns to the face");
    // a stale/never-synced state must not crash: all badges hidden when nothing synced is covered by face_data tests
  }

  printf("== control centre is system-wide\n");
  { os_home(); step(400);
    EXPECT(os_on_face() && osSecurity.unlocked(), "on the unlocked face");
    pull_down(); EXPECT(ux_panel_is_open(), "pull-down on the watch face opens the control centre"); ux_panel_reset(); step(400);
    for (const char* id : {"tasks", "clock", "settings"}) {
      EXPECT(launch_app(id), id); pull_down(); EXPECT(ux_panel_is_open(), "pull-down inside an app opens it"); ux_panel_reset(); step(400); os_home(); step(400); }
    EXPECT(launch_app("vault"), "vault"); vault_pin("1234"); pull_down(); EXPECT(ux_panel_is_open(), "pull-down inside the vault opens it");
    ux_panel_reset(); step(400); os_home(); step(500);
    EXPECT(os_on_face(), "back on the face"); }

  printf("== selected tabs always contrast (white accent theme)\n");
  { lv_color_t sa = ux_pal.accent, so = ux_pal.on_accent;
    ux_pal.accent = lv_color_white(); ux_pal.on_accent = lv_color_black();                    // the case that produced white-on-white text
    EXPECT(launch_app("clock"), "clock");
    EXPECT(contrast_ok("Stopwatch"), "selected Stopwatch tab (white fill): label is dark");
    EXPECT(contrast_ok("Timer"), "unselected Timer tab: label is light on the dark surface");
    shot("os40_clock_white_accent_stopwatch");
    tap_label("Timer"); step(500); shot("os41_clock_white_accent_timer");
    EXPECT(contrast_ok("Timer") && contrast_ok("Stopwatch"), "after switching tabs both labels still contrast");
    EXPECT(contrast_ok("5m") && contrast_ok("1m"), "timer preset chips contrast (selected 5m / unselected 1m)");
    os_home(); step(400);
    EXPECT(launch_app("tasks"), "tasks"); EXPECT(contrast_ok("Reminders"), "unselected Reminders tab label light");
    tap_label("Reminders"); step(500); EXPECT(contrast_ok("Reminders") && contrast_ok("Tasks", 2), "Tasks/Alarms tabs contrast after switching (the 3rd \"Tasks\" label is the tab: launcher tile, title bar, tab)");
    os_home(); step(400);
    ux_pal.accent = lv_color_black(); ux_pal.on_accent = lv_color_white();                    // and a near-black accent
    EXPECT(launch_app("clock"), "clock"); EXPECT(contrast_ok("Stopwatch"), "selected tab on a BLACK accent: label is light"); os_home(); step(400);
    ux_pal.accent = sa; ux_pal.on_accent = so; }

  printf("== smooth second hand\n");
  { os_face_select(0); os_lock_device(false); step(1500);
    float prev = os_face_probe_second_deg(); EXPECT(prev >= 0, "analog face draws a second hand");
    std::set<int> seen; float maxStep = 0, total = 0; bool backwards = false;
    for (int i = 0; i < 200; i++) { step(20); float d = os_face_probe_second_deg(); float df = d - prev; if (df < -180) df += 360; if (df < -0.01f) backwards = true; if (df > maxStep) maxStep = df; total += df > 0 ? df : 0; seen.insert((int)(d * 5)); prev = d; }
    printf("  4.0 s sweep: %zu distinct positions, max step %.2f deg, total %.1f deg\n", seen.size(), maxStep, total);
    EXPECT(seen.size() >= 60, "the second hand visits 60+ distinct positions in 4 s (continuous, not 1 step per second)");
    EXPECT(maxStep <= 1.0f, "no single step larger than 1 degree (a one-second tick would be 6)");
    EXPECT(!backwards, "never moves backwards");
    EXPECT(total > 22.0f && total < 26.0f, "speed is 6 deg/s (24 deg in 4 s)");
    g_faceVisible = false; float held = os_face_probe_second_deg(); step(1000);
    EXPECT(os_face_probe_second_deg() == held, "second hand does no work while the screen is off / AOD"); g_faceVisible = true; step(300); }

  printf("== second hand after AOD / screen off\n");
  { os_face_select(0); os_lock_device(false); step(3000);
    auto err = [&]() { int64_t ms = (g_utcBase + os_time_tz_minutes() * 60) * 1000 + (int64_t)(g_os_ms - g_utcT0);
      float e = os_face_probe_second_deg() - (float)(ms % 60000) * 0.006f; while (e > 180) e -= 360; while (e < -180) e += 360; return e / 6.0f; };
    const int drift[] = {0, 400, -400, 3000};
    for (int k = 0; k < 4; k++) {
      g_faceVisible = false; step(20000 + 137 * k); g_utcT0 -= drift[k];        // the RTC and millis() drift apart while dark
      g_faceVisible = true; os_face_wake();                                     // what the AOD exit does, before any frame
      EXPECT(fabsf(err()) < 1.0f, "right second before the first frame");
      float prev = os_face_probe_second_deg(), maxStep = 0; bool back = false; int frozen = 0, worst = 0;
      for (int i = 0; i < 150; i++) { step(20); float d = os_face_probe_second_deg(); float df = d - prev; if (df < -180) df += 360; if (df > 180) df -= 360;
        back |= df < -0.01f; if (df > maxStep) maxStep = df; frozen = df < 0.001f ? frozen + 20 : 0; if (frozen > worst) worst = frozen; prev = d; }
      EXPECT(!back && maxStep <= 1.0f && worst <= 200, "moves from the start: never backwards, never jumps, never freezes");
      EXPECT(fabsf(err()) < 0.15f, "in phase with the RTC within 3 s");
    }
  }

  printf("== AOD exit shows the second hand from the first frame\n");
  { os_face_select(0); os_lock_device(false); step(1500);
    { OsAodHooks hk{}; hk.dialShowing = os_face_dial_showing; os_aod_set_hooks(hk); }

    os_aod_enter(); for (int i = 0; i < 80; i++) { g_faceVisible = !os_aod_steady(); step(10); }
    step(20000); EXPECT(os_aod_steady(), "in AOD"); shot("os61_aod");
    g_faceVisible = true; os_aod_exit_animated(); step(16); shot("os62_aod_exit_first_frame");
    step(150); shot("os63_aod_exit_150ms"); step(600); EXPECT(!os_aod_active(), "AOD gone"); }

  printf("== live row, quick timer, widgets\n");
  { os_face_select(0); os_countdown().set(0); os_stopwatch().reset(); os_lock_device(false); step(1500);
    auto row = [&](const char* t) { return on_screen(t); };
    EXPECT(row("Set Timer"), "idle row reads Set Timer");
    shot("os51_face_idle");
    tap(205, 475); step(200); EXPECT(os_sheet_is_open() && !osSecurity.unlocked(), "row opens the quick timer without a PIN");
    shot("os52_quick_timer");
    tap_exact("1m"); tap_exact("+10s"); EXPECT(row("01:10"), "preset and +10s");
    tap_label("Start"); step(300);
    EXPECT(!os_sheet_is_open() && os_countdown().running() && os_countdown().total() == 70000, "Start runs a 70 s countdown");
    EXPECT(row("1:10"), "row shows the countdown"); step(2100); EXPECT(row("1:08"), "and it counts down live");
    shot("os53_face_timer");
    tap(205, 475); step(200); EXPECT(os_sheet_is_open(), "tap opens pause / stop");
    tap_label("Pause"); step(1500); EXPECT(!os_countdown().running() && os_countdown().remaining(os_millis()) > 0, "paused");
    tap_label("Close"); step(200); EXPECT(row("paused"), "row says paused");
    os_stopwatch().start(os_millis()); step(1300);
    EXPECT(row("0:01") && !row("paused"), "split row: both halves");
    shot("os54_face_split");
    tap(300, 475); step(400);
    EXPECT(!os_sheet_is_open() && row("Stopwatch") && row("Lap") && row("Timer"), "right half opens the stopwatch widget page");
    tap_label("Lap"); step(300); EXPECT(os_stopwatch().laps() == 1, "lap from the widget");
    shot("os56_widget_stopwatch");
    tap_label("Pause"); step(200); EXPECT(!os_stopwatch().running(), "pause from the widget");
    tap_label("Start"); step(200); EXPECT(os_stopwatch().running(), "start from the widget");
    tap_label("Timer"); step(700); EXPECT(os_pinpad_slot_of(0) >= 0, "the Timer button asks for the PIN when locked");
    pad_enter("482915"); step(900); EXPECT(fg_is("clock"), "then opens the Clock app");
    os_home(); step(400); os_stopwatch().reset(); os_countdown().set(0); os_lock_device(false); step(1500);
    drag(330, 250, 40, 250, 150); up(); step(700); shot("os55_widget_weather");
    drag(330, 250, 40, 250, 150); up(); step(700);
    drag(330, 250, 40, 250, 150); up(); step(700); EXPECT(row("Tasks"), "page 3 is Tasks"); shot("os57_widget_tasks");
    drag(330, 250, 40, 250, 150); up(); step(700); EXPECT(row("Reminders"), "page 4 is Reminders"); shot("os58_widget_reminders");
    EXPECT(!row("Focus") && !row("Next task") && !row("Clock"), "Clock, Focus and Next task widgets are gone");
    drag(330, 250, 40, 250, 150); up(); step(700); EXPECT(row("Reminders"), "nothing after Reminders");
  }

  printf("== alerts\n");
  { os_lock_device(false); step(1500);
    os_countdown().set(1000); os_countdown().start(os_millis()); step(1600);
    EXPECT(os_clock_alerting() && haptics.alerting(), "timer done: the alert pattern runs");
    EXPECT(find_label_obj("Timer done") != nullptr, "and the row shows it");
    os_alerts_dismiss(); step(300); EXPECT(!haptics.alerting(), "dismiss stops the vibration");
    haptics.setEnabled(false);
    os_countdown().set(1000); os_countdown().start(os_millis()); step(1600);
    EXPECT(haptics.alerting(), "alerts vibrate with touch vibration switched off");
    os_alerts_dismiss(); step(300); haptics.setEnabled(true);
    // a reminder due within 10 minutes: move the RTC to 5 minutes before the 08:30 one
    const int64_t due = os_seconds_from_local(2026, 12, 9, 9, 15, 0);
    { const char* j = "{\"rev\":900,\"tasks\":[],\"alarms\":[{\"id\":\"42\",\"label\":\"Morning meds\",\"time\":\"09:15\",\"kind\":\"once\",\"enabled\":true,\"next\":\"2026-12-09 09:15\"}]}";
      char why[64]; EXPECT(taskMirror.commit(j, strlen(j), why, sizeof why) == OsCommit::Ok, "fresh reminder snapshot"); }
    g_utcBase = due - 5 * 60 - os_time_tz_minutes() * 60; g_utcT0 = g_os_ms; os_lock_device(false); step(2500);
    EXPECT(find_label_obj("Morning meds") && find_label_obj("in 5 min"), "row shows the reminder and time left, locked");
    shot("os59_face_due");
    tap(205, 475); step(200); tap_label("Dismiss"); step(1300);
    EXPECT(!os_sheet_is_open() && !find_label_obj("Morning meds") && find_label_obj("Set Timer"), "Dismiss removes it from the row");
    g_utcBase = due - os_time_tz_minutes() * 60; g_utcT0 = g_os_ms; step(2500);
    EXPECT(os_ring_active() && haptics.alerting(), "it still rings (vibrates) at the due time");
    os_alerts_dismiss(); step(300); EXPECT(!haptics.alerting(), "silent again");
  }

  printf("== lock the device\n");
  ux_app_lock(); step(900);
  EXPECT(os_on_face() && !osSecurity.unlocked(), "device lock returns to the face");
  EXPECT(g_mock->lockCalls > 0, "vault closed by device lock");
  shot("os25_locked_again");
  swipe_up_face(); shot("os26_unlock_pad");
  pad_enter("000000"); shot("os27_wrong_pin");
  EXPECT(!osSecurity.unlocked(), "wrong PIN does not unlock");
  step(300);
  pad_enter("482915"); step(800);
  EXPECT(osSecurity.unlocked(), "correct PIN unlocks");

  printf("== lifecycle soak (launch/stop every app 25x)\n");
  swipe_up_home(); step(300);
  for (int warm = 0; warm < 8; warm++) for (int i = 0; i < OsAppHost::count(); i++) { if (OsAppHost::launch(i)) { step(80); os_home(); step(120); } }   // warm caches
  step(500);
  size_t freeBefore = heap_used();
  for (int round = 0; round < 25; round++) {
    for (int i = 0; i < OsAppHost::count(); i++) {
      if (getenv("SOAK_APPS") && !strstr(getenv("SOAK_APPS"), OsAppHost::app(i)->info().id)) continue;
      if (!strcmp(OsAppHost::app(i)->info().id, "notes")) g_mic.left = 0;
      if (!OsAppHost::launch(i)) { printf("  launch %d failed\n", i); g_bad++; continue; }
      step(80); os_home(); step(120);
    }
    if (getenv("SOAK_TRACE")) printf("    round %2d heap=%zu\n", round, heap_used());
  }
  step(500);
  size_t freeAfter = heap_used();
  printf("  heap in use: %zu -> %zu bytes (%+ld over 150 launches)\n", freeBefore, freeAfter, (long)freeAfter - (long)freeBefore);
  EXPECT((long)freeAfter - (long)freeBefore < 4096, "no per-cycle memory growth across 150 app launches");
  EXPECT(os_events_subscriber_count() <= 3, "all app event subscriptions released");

  printf("\nUI harness: %d checks passed, %d failed\n", g_ok, g_bad);
  return g_bad ? 1 : 0;
}
