// Shell tests: control centre, widget carousel, unlock gesture, face timers, gesture conflicts.
//   make -f Makefile.shell LVGL_DIR=/path/to/lvgl-9.2.2 -j4 && mkdir -p shots && ./test_shell
// The control centre is tested with the gate removed, i.e. as it behaves once os_core.cpp stops installing it.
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
#include "os/task_mirror.h"
#include "os/widget_store.h"
#include "board_sim.h"
#include "os/os_port.h"
#include "haptic_manager.h"
#include <vector>
#include <string>
#include <string.h>
#include <stdio.h>
#include <functional>
#include <stdlib.h>
extern int os_pinpad_slot_of(int digit);

#include "harness_core.inc"
#include "mock_backend.inc"

static int g_ok = 0, g_bad = 0;
#define EXPECT(c, msg) do { if (c) g_ok++; else { g_bad++; printf("  FAIL  %s   (%s)\n", msg, #c); } } while (0)
static FakeRadio g_radio;
static int64_t g_utcBase = 0; static uint32_t g_utcT0 = 0;
static int64_t utc_src() { return g_utcBase + (int64_t)(g_os_ms - g_utcT0) / 1000; }
static bool g_faceVisible = true;

static lv_obj_t* find_in(lv_obj_t* root, const char* text) {
  for (uint32_t i = 0; i < lv_obj_get_child_count(root); i++) {
    lv_obj_t* c = lv_obj_get_child(root, i);
    if (lv_obj_has_flag(c, LV_OBJ_FLAG_HIDDEN)) continue;
    if (lv_obj_check_type(c, &lv_label_class) && strstr(lv_label_get_text(c), text)) return c;
    if (lv_obj_t* r = find_in(c, text)) return r;
  }
  return nullptr;
}
static bool on_screen(const char* text) { lv_obj_t* t = ux_nav_top(); return t && find_in(t, text); }
static bool on_top(const char* text) { return find_in(lv_layer_top(), text) != nullptr; }
static lv_obj_t* face_pager() {
  lv_obj_t* t = ux_nav_top();
  for (uint32_t i = 0; i < lv_obj_get_child_count(t); i++) if (lv_obj_has_flag(lv_obj_get_child(t, i), LV_OBJ_FLAG_SCROLL_ONE)) return lv_obj_get_child(t, i);
  return t;
}
static void page_to(int i) { lv_obj_scroll_to_x(face_pager(), UX_W * i, LV_ANIM_OFF); step(1200); }
static void pull_down() { drag(205, 8, 205, 300, 260); up(); step(700); }
static int sheet_bottom() {                       // lowest visible pixel row of the control centre (0 = fully away)
  lv_obj_t* top = lv_layer_top();
  for (uint32_t i = 0; i < lv_obj_get_child_count(top); i++) {
    lv_obj_t* c = lv_obj_get_child(top, i);
    if (find_in(c, "Brightness")) { lv_obj_update_layout(c); int b = lv_obj_get_y(c) + lv_obj_get_height(c); return b > 0 ? b : 0; }
  }
  return 0;
}
static void pad_enter(const char* pin) {
  for (const char* c = pin; *c; c++) {
    int slot = os_pinpad_slot_of(*c - '0'); if (slot < 0) return;
    int col = slot <= 8 ? slot % 3 : 1, row = slot <= 8 ? slot / 3 : 3;
    tap(37 + col * 116 + 52, 226 + row * 68 + 28); step(60);
  }
  step(600);
}
static void unlock() { os_begin_unlock(); step(500); pad_enter("482915"); step(600); os_home(); step(600); }
static void launch(const char* id) { OsAppHost::launch(OsAppHost::find(id)); step(600); }

static long g_invalidPx = 0; static int g_fullInvalid = 0;
static void inv_cb(lv_event_t* e) {
  const lv_area_t* a = (const lv_area_t*)lv_event_get_param(e);
  long px = (long)lv_area_get_width(a) * lv_area_get_height(a);
  g_invalidPx += px; if (px >= (long)UX_W * UX_H) g_fullInvalid++;
}

int main() {
  setvbuf(stdout, nullptr, _IONBF, 0);
  if (system("rm -rf /tmp/osfs_sh && mkdir -p /tmp/osfs_sh/lfs /tmp/osfs_sh/sd/FACES shots")) return 2;
  if (system("cp -r ../../sdcard_template/FACES/Neon ../../sdcard_template/FACES/Terminal /tmp/osfs_sh/sd/FACES/")) return 2;
  os_fs_set_root("/tmp/osfs_sh/lfs"); os_fs_set_sd_root("/tmp/osfs_sh/sd");
  g_utcBase = 1796783990 - 4 * 3600; g_utcT0 = 1000;
  os_set_utc_source(utc_src);
  lv_init(); lv_tick_set_cb(tick_cb);
  g_disp = lv_display_create(UX_W, UX_H);
  static uint8_t buf1[UX_W * 40 * 2], buf2[UX_W * 40 * 2];
  lv_display_set_buffers(g_disp, buf1, buf2, sizeof(buf1), LV_DISPLAY_RENDER_MODE_PARTIAL);
  lv_display_set_color_format(g_disp, LV_COLOR_FORMAT_RGB565); lv_display_set_flush_cb(g_disp, flush_cb);
  lv_display_add_event_cb(g_disp, inv_cb, LV_EVENT_INVALIDATE_AREA, nullptr);
  lv_indev_t* in = lv_indev_create(); lv_indev_set_type(in, LV_INDEV_TYPE_POINTER); lv_indev_set_read_cb(in, indev_read);
  static Mock mock; ux_set_backend(&mock); ux_theme_init(0); haptics.begin();
  OsBootCfg cfg{}; cfg.linkTransport = &g_radio; cfg.fwVersion = "host";
  cfg.hooks.faceVisible = [] { return g_faceVisible; }; cfg.hooks.wakeScreen = [] {}; cfg.hooks.keepAwake = [] {};
  cfg.hooks.writeUtc = [](int64_t u) { g_utcBase = u; g_utcT0 = g_os_ms; };
  os_boot(cfg); ventunoLink.setAdvertising(true);
  ux_panel_set_gate(nullptr);
  step(400);
  EXPECT(osSecurity.setInitialPin("482915") == OsPinStatus::Ok, "PIN stored");

  printf("== widget carousel: placeholders\n");
  { const char* key[4] = {"No weather yet", "Stopwatch", "Not synced yet", "Not synced yet"};
    const char* shotName[4] = {"sh01_w_weather_empty", "sh02_w_stopwatch", "sh03_w_tasks_empty", "sh04_w_reminders_empty"};
    drag(340, 250, 40, 250, 240); up(); step(900);
    EXPECT(lv_obj_get_scroll_x(face_pager()) == UX_W, "one swipe moves exactly one page");
    for (int i = 0; i < 4; i++) { page_to(i + 1); EXPECT(on_screen(key[i]), key[i]); shot(shotName[i]); }
    page_to(4); drag(340, 250, 40, 250, 240); up(); step(900); EXPECT(lv_obj_get_scroll_x(face_pager()) == 4 * UX_W, "four widget pages, no more");
    page_to(0); }

  printf("== unlock gesture: double-tap\n");
  tap(205, 120); step(900); EXPECT(os_pinpad_slot_of(0) < 0, "a single tap does nothing");
  tap(205, 120); step(900); EXPECT(os_pinpad_slot_of(0) < 0, "two slow taps do nothing");
  step(600);
  drag(205, 300, 205, 200, 120); up(); tap(205, 200); step(700); EXPECT(os_pinpad_slot_of(0) < 0, "swipe then tap is not a double-tap");
  step(600);
  tap(205, 130); tap(208, 134); step(700);
  EXPECT(os_pinpad_slot_of(0) >= 0 && !osSecurity.unlocked(), "double-tap opens the PIN pad, PIN still required");
  shot("sh06_unlock_pad");
  pad_enter("482915"); step(600);
  EXPECT(osSecurity.unlocked() && ux_nav_depth() == 2, "PIN unlocks into the launcher");
  shot("sh07_launcher");

  printf("== launcher / swipes\n");
  { lv_obj_t* body = lv_obj_get_child(ux_nav_top(), lv_obj_get_child_count(ux_nav_top()) - 1);
    EXPECT(!lv_obj_has_flag(body, LV_OBJ_FLAG_SCROLLABLE), "six tiles fit: launcher does not scroll under the Home swipe"); }
  drag(10, 250, 70, 250, 500); up(); step(800);
  EXPECT(ux_nav_depth() == 2, "short back swipe is cancelled");
  { lv_obj_t* face = lv_obj_get_child(lv_screen_active(), 0);
    EXPECT(lv_obj_has_flag(face, LV_OBJ_FLAG_HIDDEN), "cancelled back swipe leaves the face hidden again");
    g_invalidPx = 0; step(3000);
    EXPECT(g_invalidPx < 410 * 60 * 4, "face does not redraw behind the launcher"); }

  printf("== no face work while an app is open\n");
  launch("tasks"); step(1500);
  ventunoLink.onConnected(); step(100);
  g_invalidPx = 0; step(5000);
  EXPECT(g_invalidPx < 410 * 60 * 6, "5 s in an app: only title bar updates, no face redraw");

  printf("== control centre everywhere, no vault items\n");
  pull_down(); EXPECT(ux_panel_is_open(), "opens inside an app");
  EXPECT(on_top("Bluetooth") && on_top("Lock") && on_top("Always-on") && on_top("Brightness"), "has the four controls");
  EXPECT(!on_top("Dashboard") && !on_top("AP mode") && !on_top("Settings"), "no Dashboard / AP mode / vault settings");
  shot("sh08_panel_in_app");
  drag(205, 260, 205, 230, 200); up(); step(600);
  EXPECT(ux_panel_is_open() && sheet_bottom() == 288, "a small upward drag re-seats the open sheet");
  drag(205, 268, 205, 30, 160); up(); step(700); EXPECT(!ux_panel_is_open() && sheet_bottom() == 0, "flick up closes");
  drag(205, 8, 205, 50, 500); up(); step(700);
  EXPECT(!ux_panel_is_open() && sheet_bottom() == 0, "a short pull snaps back shut, sheet not left hanging");
  pull_down(); mock.bleOn = false; step(700); EXPECT(on_top("Off"), "state refreshes while open");
  mock.bleOn = true;
  os_home(); step(600); EXPECT(!ux_panel_is_open() && sheet_bottom() == 0, "Home closes it");
  pull_down(); EXPECT(ux_panel_is_open(), "opens on the launcher");
  os_home(); step(600); os_home(); step(600);
  EXPECT(os_on_face(), "on the face");
  pull_down(); EXPECT(ux_panel_is_open(), "opens on the face"); shot("sh09_panel_on_face");
  { int before = mock.lockCalls; lv_obj_t* l = find_in(lv_layer_top(), "Lock\nnow");
    if (l) { lv_area_t a; lv_obj_get_coords(lv_obj_get_parent(l), &a); tap((a.x1 + a.x2) / 2, (a.y1 + a.y2) / 2); }
    step(900);
    EXPECT(!osSecurity.unlocked() && os_on_face() && !ux_panel_is_open() && mock.lockCalls > before, "Lock tile locks the device"); }
  pull_down(); EXPECT(ux_panel_is_open(), "available on the locked face"); ux_panel_reset(); step(300);
  drag(20, 20, 140, 140, 250); up(); step(600);
  EXPECT(ux_nav_depth() == 1, "corner drag triggers one gesture at most"); ux_panel_reset(); step(300);

  printf("== face keeps receiving events after a lock\n");
  board_push(true, 4, "{\"rev\":9,\"weather\":{\"ok\":true,\"city\":\"Bengaluru\",\"temp_c\":22.4,\"humidity\":71,\"wind_kmh\":8,\"condition\":\"Partly cloudy\",\"at\":\"2026-12-09 03:30\"},"
                      "\"next\":{\"title\":\"Pay electricity bill\",\"time\":\"17:00\",\"date\":\"2026-12-09\"},\"focus\":{\"events\":7,\"off_task\":2,\"focus_pct\":84}}");
  step(300);
  EXPECT(widgetStore.get().rev == 9, "widgets committed");
  page_to(1); EXPECT(on_screen("Partly cloudy") && on_screen("22"), "weather shown"); shot("sh10_w_weather");
  page_to(0);
  board_push(false, 1, "{\"rev\":1,\"tasks\":[{\"id\":\"t1\",\"title\":\"Pay electricity bill\",\"date\":\"2026-12-09\",\"time\":\"17:00\",\"done\":false},"
                       "{\"id\":\"t2\",\"title\":\"Call Dr. Rao\",\"date\":\"2026-12-09\",\"time\":\"10:30\",\"done\":false},"
                       "{\"id\":\"t3\",\"title\":\"Next week thing\",\"date\":\"2026-12-16\",\"time\":\"\",\"done\":false}],"
                       "\"alarms\":[{\"id\":\"a1\",\"label\":\"Water plants\",\"time\":\"19:00\",\"kind\":\"once\",\"enabled\":true,\"next\":\"2026-12-09 19:00\"}]}");
  step(400);
  page_to(3); EXPECT(on_screen("Pay electric") && on_screen("Call Dr. Rao") && !on_screen("Next week thing"), "locked: today's tasks only, readable"); shot("sh13_w_tasks_locked");
  page_to(4); EXPECT(on_screen("Water plants"), "reminders widget"); shot("sh14_w_reminders");
  page_to(0); unlock();
  page_to(3);
  taskMirror.setTaskDone("t1", true); os_events_post(OS_EV_SNAPSHOT_COMMIT); step(1500);
  EXPECT(!on_screen("Pay electric") && on_screen("Call Dr. Rao"), "a task ticked on the watch leaves the widget");
  g_radio.conn = false; ventunoLink.onDisconnected(); step(1500); EXPECT(on_screen("From the last sync"), "offline data is labelled");

  printf("== widget cards: tap, cover, come back\n");
  page_to(3); tap(205, 140); step(900);
  EXPECT(OsAppHost::foreground() == OsAppHost::find("tasks"), "tapping the tasks card opens Tasks");
  drag(10, 250, 390, 250, 200); up(); step(900);                 // swipe back onto the face
  EXPECT(os_on_face() && on_screen("Call Dr. Rao"), "the card is rebuilt when the face is revealed");
  os_lock_device(false); step(900);
  page_to(3); tap(205, 140); step(900);
  EXPECT(os_pinpad_slot_of(0) >= 0 && OsAppHost::foreground() < 0, "locked: a card tap asks for the PIN");
  ux_nav_pop(); step(600);
  EXPECT(os_on_face() && on_screen("Tasks"), "cancel returns to the same widget");
  tap(205, 40); step(100); tap(205, 40); step(700);
  EXPECT(os_pinpad_slot_of(0) >= 0, "double-tap works on a widget page too");
  ux_nav_pop(); step(600); page_to(0); unlock(); page_to(1);

  printf("== stale weather\n");
  g_utcBase += 5 * 3600; step(100); page_to(0); page_to(1);
  EXPECT(on_screen("Out of date") && !on_screen("Partly cloudy"), "stale weather is not shown as current"); shot("sh16_w_weather_stale");

  printf("== wake returns to the face\n");
  page_to(3); g_faceVisible = false; step(1500); g_faceVisible = true; step(800);
  EXPECT(lv_obj_get_scroll_x(face_pager()) == 0, "after a dark screen the dial is shown");

  printf("== second hand does not repaint the whole face\n");
  os_face_select(0); os_lock_device(false); step(1500);
  g_fullInvalid = 0; step(3000);
  EXPECT(g_fullInvalid == 0, "no full-screen invalidation in 3 s of ticking");

  printf("== page changes in the middle of animations\n");
  unlock();
  for (int ms = 0; ms < 200; ms += 20) {            // PWR-style instant lock during a push / swipe / animated lock
    launch("settings"); os_lock_device(false); unlock();
    OsAppHost::launch(OsAppHost::find("tasks")); step(ms); os_lock_device(false); step(400); unlock();
    launch("tasks"); down(10, 250); move(120, 250); os_lock_device(false); move(200, 250); up(); step(400); unlock();
    os_lock_device(true); step(ms); os_lock_device(false); step(400);
    EXPECT(os_on_face() && ux_nav_depth() == 1, "lands on one face");
    unlock();
  }
  EXPECT(os_events_subscriber_count() <= 3, "no subscriptions left by discarded faces");

  printf("== controls keep their own sideways drags\n");
  { launch("tasks"); step(600);
    lv_obj_t* sl = lv_slider_create(ux_nav_top()); lv_obj_set_pos(sl, 20, 300); lv_obj_set_size(sl, 370, 20); lv_slider_set_range(sl, 0, 100); step(100);
    int d0 = ux_nav_depth();
    drag(30, 310, 330, 310, 250); up(); step(600);
    EXPECT(ux_nav_depth() == d0 && lv_slider_get_value(sl) > 50, "dragging a slider from its left end is not Back");
    drag(10, 200, 330, 200, 250); up(); step(600);
    EXPECT(ux_nav_depth() == d0 - 1, "edge back still works beside it");
    os_home(); step(500); }

  printf("== modal blocks the Home swipe\n");
  launch("tasks"); ux_confirm("Test?", "modal", [] {}); step(400);
  drag(205, 498, 205, 330, 200); up(); step(500);
  EXPECT(OsAppHost::foreground() >= 0, "swipe up under a dialog does not go Home");

  printf("== SD face packs\n");
  { lv_obj_t* l = find_in(lv_layer_top(), "Cancel");  // close the dialog
    if (l) { lv_area_t a; lv_obj_get_coords(lv_obj_get_parent(l), &a); tap((a.x1 + a.x2) / 2, (a.y1 + a.y2) / 2); step(400); } }
  os_home(); step(500); os_home(); step(500);
  for (const char* n : {"Neon", "Terminal"}) {
    EXPECT(os_face_pack_use(n), n); ux_nav_set_root(os_face_page()); step(1500);
    shot(!strcmp(n, "Neon") ? "sh17_face_sd_neon" : "sh18_face_sd_terminal");
  }

  printf("\nshell tests: %d passed, %d failed\n", g_ok, g_bad);
  return g_bad ? 1 : 0;
}
