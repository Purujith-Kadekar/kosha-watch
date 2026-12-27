// Agent 1 tests: app teardown, overlays, alarm-inside-app, events.   make -f Makefile.agent1 agent1_harness && ./agent1_harness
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
#include "board_sim.h"
#include "os/os_port.h"
#include "os/os_apphost.h"
#include "os/os_chrome.h"
#include "os/os_hardware.h"
#include "haptic_manager.h"
#include <vector>
#include <string>
#include <string.h>
#include <stdio.h>
#include <functional>
#include <stdlib.h>
#include <malloc.h>
#include <set>
#include <unistd.h>
extern int os_pinpad_slot_of(int digit);
void ux_vault_lock();

#include "harness_core.inc"
#include "mock_backend.inc"

static int g_ok = 0, g_bad = 0, g_yes = 0;
#define CHECK(c, m) do { if (c) g_ok++; else { g_bad++; printf("  FAIL: %s\n", m); } } while (0)
static FakeRadio g_radio; static ToneMic g_mic;
static int64_t g_utcBase = 1796783990 - 4 * 3600; static uint32_t g_utcT0 = 1000;
static int64_t utc_src() { return g_utcBase + (int64_t)(g_os_ms - g_utcT0) / 1000; }
static size_t heap_used() { return (size_t)mallinfo2().uordblks; }
static void yes() { g_yes++; }

static int visible_app_overlays() {
  int n = 0; lv_obj_t* top = lv_layer_top();
  for (uint32_t i = 0; i < lv_obj_get_child_count(top); i++) {
    lv_obj_t* c = lv_obj_get_child(top, i);
    if (!lv_obj_has_flag(c, OS_OVERLAY_SYSTEM) && !lv_obj_has_flag(c, LV_OBJ_FLAG_HIDDEN)) n++;
  }
  return n;
}
static lv_obj_t* label_in(lv_obj_t* root, const char* text) {
  if (lv_obj_has_flag(root, LV_OBJ_FLAG_HIDDEN)) return nullptr;
  if (lv_obj_check_type(root, &lv_label_class) && strstr(lv_label_get_text(root), text)) return root;
  for (uint32_t i = 0; i < lv_obj_get_child_count(root); i++) if (lv_obj_t* r = label_in(lv_obj_get_child(root, i), text)) return r;
  return nullptr;
}
static bool launch(int i) { bool ok = OsAppHost::launch(i); step(500); return ok; }

static int g_evUser = 0; static int g_evCount = 0; static int32_t g_evA = 0;
static void ev_cb(const OsEvent& e, void* u) { g_evUser = *(int*)u; g_evCount++; g_evA = e.a; }

int main(int, char** argv) {
  if (!getenv("GLIBC_TUNABLES")) { setenv("GLIBC_TUNABLES", "glibc.malloc.tcache_count=0", 1); execv("/proc/self/exe", argv); }
  system("rm -rf /tmp/osfs_a1 && mkdir -p /tmp/osfs_a1/lfs /tmp/osfs_a1/sd");
  os_fs_set_root("/tmp/osfs_a1/lfs"); os_fs_set_sd_root("/tmp/osfs_a1/sd");
  os_set_utc_source(utc_src);
  lv_init(); lv_tick_set_cb(tick_cb);
  g_disp = lv_display_create(UX_W, UX_H);
  static uint8_t buf1[UX_W * 40 * 2], buf2[UX_W * 40 * 2];
  lv_display_set_buffers(g_disp, buf1, buf2, sizeof(buf1), LV_DISPLAY_RENDER_MODE_PARTIAL);
  lv_display_set_color_format(g_disp, LV_COLOR_FORMAT_RGB565); lv_display_set_flush_cb(g_disp, flush_cb);
  lv_indev_t* in = lv_indev_create(); lv_indev_set_type(in, LV_INDEV_TYPE_POINTER); lv_indev_set_read_cb(in, indev_read);
  static Mock mock; ux_set_backend(&mock); ux_theme_init(0); haptics.begin();
  OsBootCfg cfg{}; cfg.linkTransport = &g_radio; cfg.mic = &g_mic; cfg.fwVersion = "a1";
  cfg.hooks.faceVisible = [] { return true; }; cfg.hooks.wakeScreen = [] {}; cfg.hooks.keepAwake = [] {}; cfg.hooks.writeUtc = [](int64_t u) { g_utcBase = u; g_utcT0 = g_os_ms; };
  os_boot(cfg); ventunoLink.setAdvertising(true); step(300);
  ventunoLink.onConnected(); step(100);
  static const char* SNAP = "{\"v\":1,\"rev\":1,\"tasks\":[{\"id\":\"t11\",\"title\":\"Pay\",\"done\":false}],\"alarms\":[{\"id\":\"a1\",\"label\":\"Gym\",\"time\":\"08:30\",\"enabled\":true}]}";
  board_push(false, 1, SNAP); step(1500);
  osSecurity.markUnlocked(); step(100);
  int napps = OsAppHost::count();
  printf("apps: %d\n", napps);

  printf("== events\n");
  { static int owner = 1, user = 42;
    int tok = os_events_subscribe_user(ev_cb, &owner, &user, os_ev_bit(OS_EV_POWER_STATE)); os_events_pump(); g_evCount = 0;
    for (int i = 0; i < 100; i++) os_events_post(OS_EV_POWER_STATE, i);
    os_events_pump();
    CHECK(g_evUser == 42, "subscriber gets its user pointer");
    CHECK(g_evCount == 1 && g_evA == 99, "queued state events collapse to the latest");
    os_events_unsubscribe(tok); }

  printf("== launch during a page transition\n");
  { ux_nav_push(lv_obj_create(nullptr)); int d = ux_nav_depth();
    CHECK(ux_nav_busy() && !OsAppHost::launch(0) && OsAppHost::foreground() < 0 && ux_nav_depth() == d, "launch refused while busy, no ghost app");
    step(500); ux_nav_pop(); step(500); }

  printf("== 150 open/close cycles per app, dialogs open, three exit paths\n");
  for (int a = 0; a < napps; a++) {
    const char* id = OsAppHost::app(a)->info().id;
    bool vault = !strcmp(id, "vault");
    int bad = 0; size_t before = 0;
    auto cycle = [&](int i) {
      if (!launch(a)) { bad++; return; }
      if (vault && (i & 1)) { ux_nav_push(ux_list_page()); step(500); ux_nav_push(ux_settings_page()); step(400); if (!tap_label("Change PIN")) bad++; step(200); if (!visible_app_overlays()) bad++; }
      else { ux_confirm("Delete?", "test", yes); ux_toast("open toast"); }
      step(300);
      if (i % 3 == 0) os_home();
      else if (i % 3 == 1) ux_nav_pop();
      else os_lock_device(false);
      if (vault && (i & 1) && i % 3 == 1) { for (int n = 0; n < 3 && OsAppHost::foreground() >= 0; n++) { step(500); ux_nav_pop(); } }
      step(2600);
      if (OsAppHost::foreground() >= 0 || visible_app_overlays() || label_in(lv_layer_top(), "Delete?")) bad++;
      if (i % 3 == 2) { osSecurity.markUnlocked(); step(200); }
    };
    for (int i = 0; i < 12; i++) cycle(i);             // warm caches
    before = heap_used();
    for (int i = 0; i < 150; i++) cycle(i);
    long grew = (long)heap_used() - (long)before;
    printf("  %-10s grew %ld bytes, %d bad cycles\n", id, grew, bad);
    CHECK(bad == 0, "every cycle leaves no app and no overlay");
    CHECK(grew < 150, "no per-cycle heap growth (under 1 byte per cycle; allocator jitter is about 64 B)");
  }
  CHECK(g_yes == 0, "no confirm action ever fired");

  printf("== dialog cannot survive a device lock or a vault auto-lock\n");
  { int v = OsAppHost::find("vault");
    CHECK(launch(v), "vault"); ux_confirm("Delete?", "x", yes); step(100); os_lock_device(false); step(400);
    CHECK(!label_in(lv_layer_top(), "Delete?"), "confirm gone after device lock");
    osSecurity.markUnlocked(); step(100);
    CHECK(launch(v), "vault"); ux_confirm("Delete?", "x", yes); step(100); ux_vault_lock(); step(600);
    CHECK(!label_in(lv_layer_top(), "Delete?"), "confirm gone after vault auto-lock");
    ux_confirm("Again?", "x", yes); step(100);
    CHECK(label_in(lv_layer_top(), "Again?"), "confirm dialogs still work afterwards");
    os_home(); step(500); }

  printf("== alarm while inside each app, then dismiss\n");
  for (int a = 0; a < napps; a++) {
    const char* id = OsAppHost::app(a)->info().id;
    CHECK(launch(a), "launch");
    ux_confirm("Keep?", "x", yes); step(200);
    lv_obj_t* page = lv_screen_active();
    char js[256]; snprintf(js, sizeof js, "{\"rev\":%d,\"tasks\":[],\"alarms\":[{\"id\":\"a7\",\"label\":\"Meds\",\"time\":\"08:30\",\"kind\":\"daily\",\"enabled\":true,\"next\":\"2026-12-%02d 08:30\"}]}", 10 + a, 10 + a);
    board_push(false, 10 + a, js); step(600);
    g_utcBase = 1796783990 + 30 * 60 + (int64_t)(a + 1) * 86400; g_utcT0 = g_os_ms; step(11500);
    bool rang = label_in(lv_layer_top(), "Dismiss") != nullptr;
    CHECK(rang, id);
    drag(205, 498, 205, 250, 200); up(); step(400);
    CHECK(OsAppHost::foreground() == a, "swipe-up is ignored while an alarm rings");
    tap_label("Dismiss"); step(400);
    CHECK(!label_in(lv_layer_top(), "Dismiss"), "alarm dismissed");
    CHECK(OsAppHost::foreground() == a && lv_screen_active() == page && label_in(lv_layer_top(), "Keep?"), "app and its dialog intact");
    os_home(); step(2600);
  }

  printf("== PWR silences an alarm\n");
  { board_push(false, 40, "{\"rev\":40,\"tasks\":[],\"alarms\":[{\"id\":\"a9\",\"label\":\"Meds\",\"time\":\"08:30\",\"kind\":\"daily\",\"enabled\":true,\"next\":\"2026-12-30 08:30\"}]}"); step(600);
    g_utcBase = 1796783990 + 30 * 60 + (int64_t)21 * 86400; g_utcT0 = g_os_ms; step(11500);
    CHECK(label_in(lv_layer_top(), "Dismiss") != nullptr, "alarm rings");
    os_alerts_dismiss(); step(2000);
    CHECK(!label_in(lv_layer_top(), "Dismiss"), "os_alerts_dismiss closes it and it stays closed"); }

  printf("== link dot\n");
  { CHECK(launch(0), "launch");
    lv_obj_t* d = os_chrome_link_dot();
    CHECK(d && !lv_obj_has_flag(d, LV_OBJ_FLAG_HIDDEN), "shown inside an app");
    os_home(); step(500);
    CHECK(lv_obj_has_flag(d, LV_OBJ_FLAG_HIDDEN), "hidden outside apps"); }

  printf("\n%d passed, %d failed\n", g_ok, g_bad);
  return g_bad ? 1 : 0;
}
