// Tasks app on the REAL shell + LVGL with synthetic touch. Build/run: make -f Makefile.ventuno ui LVGL_DIR=... [ARCH=-m32]
// -DVL_BASELINE_FORMAT feeds the old placeholder protocol (numeric ids, "repeat") so the delete checks can be run
// against the v7.1 baseline sources: with ARCH=-m32 they fail there (long-press on an alarm deletes a task).
#include <src/widgets/buttonmatrix/lv_buttonmatrix_private.h>
#include "lvgl.h"
#include "ux_theme.h"
#include "ux_backend.h"
#include "ux_screens.h"
#include "ux_nav.h"
#include "ux_widgets.h"
#include "ap_mode_manager.h"
#include "os/shell.h"
#include "os/os_security.h"
#include "os/os_unlock.h"
#include "os/os_storage.h"
#include "os/os_time.h"
#include "os/os_port.h"
#include "os/task_mirror.h"
#include "board_sim.h"
#include "haptic_manager.h"
#include <vector>
#include <string>
#include <functional>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
extern int os_pinpad_slot_of(int digit);
#include "harness_core.inc"
#include "mock_backend.inc"

static int g_ok = 0, g_bad = 0;
#define EXPECT(c, msg) do { if (c) g_ok++; else { g_bad++; printf("  FAIL  %s   (%s)\n", msg, #c); } } while (0)
static FakeRadio g_radio;
static ToneMic g_mic;

static lv_obj_t* find_label(const char* text) {
  std::function<lv_obj_t*(lv_obj_t*)> rec = [&](lv_obj_t* root) -> lv_obj_t* {
    for (uint32_t i = 0; i < lv_obj_get_child_count(root); i++) {
      lv_obj_t* c = lv_obj_get_child(root, i);
      if (lv_obj_has_flag(c, LV_OBJ_FLAG_HIDDEN)) continue;
      if (lv_obj_check_type(c, &lv_label_class) && strstr(lv_label_get_text(c), text)) return c;
      if (lv_obj_t* r = rec(c)) return r;
    }
    return nullptr;
  };
  if (lv_obj_t* r = rec(lv_layer_top())) return r;
  return rec(lv_screen_active());
}
static bool centre_of(const char* text, int up_levels, int* x, int* y) {
  lv_obj_t* o = find_label(text); if (!o) { printf("  (label '%s' not found)\n", text); return false; }
  while (up_levels--) o = lv_obj_get_parent(o);
  lv_refr_now(NULL);
  lv_area_t a; lv_obj_get_coords(o, &a); *x = (a.x1 + a.x2) / 2; *y = (a.y1 + a.y2) / 2; return true;
}
static bool touch(const char* text, int levels, int holdMs) {
  int x, y; if (!centre_of(text, levels, &x, &y)) return false;
  down(x, y); step(holdMs); up(); step(500); return true;
}
static bool sent(const char* s) { return g_radio.ops.find(s) != std::string::npos; }
static int count_tasks() { return taskMirror.taskCount(); }

#ifdef VL_BASELINE_FORMAT
static const char* SNAP = "{\"rev\":1,\"tasks\":[{\"id\":7,\"title\":\"Pay bill\",\"date\":\"2026-12-09\",\"time\":\"17:00\",\"done\":false},"
  "{\"id\":12,\"title\":\"Call Rao\",\"date\":\"2026-12-10\",\"time\":\"10:30\",\"done\":false}],"
  "\"alarms\":[{\"id\":7,\"label\":\"Morning meds\",\"time\":\"08:00\",\"repeat\":\"daily\",\"enabled\":true,\"next\":\"2027-12-09 08:00\"},"
  "{\"id\":8,\"label\":\"Gym\",\"time\":\"18:00\",\"repeat\":\"weekly\",\"enabled\":false,\"next\":\"\"}]}";
#else
// the same ids on purpose where the two lists allow it: nothing may cross over between tasks and alarms
static const char* SNAP = "{\"v\":1,\"rev\":1,\"tasks\":[{\"id\":\"V7\",\"title\":\"Pay bill\",\"date\":\"2026-12-09\",\"time\":\"17:00\",\"end\":\"\",\"done\":false,\"src\":\"cloud\"},"
  "{\"id\":\"Ld326f87a6f8\",\"title\":\"Call Rao\",\"date\":\"2026-12-10\",\"time\":\"10:30\",\"end\":\"\",\"done\":false,\"src\":\"cloud\"}],"
  "\"alarms\":[{\"id\":\"V7\",\"label\":\"Morning meds\",\"type\":\"reminder\",\"kind\":\"daily\",\"time\":\"08:00\",\"enabled\":true,\"next\":\"2027-12-09T08:00\"},"
  "{\"id\":\"r8\",\"label\":\"Gym\",\"type\":\"reminder\",\"kind\":\"weekly\",\"time\":\"18:00\",\"enabled\":false,\"next\":\"\"}]}";
#endif

static void push_snapshot(const char* js) {
#ifdef VL_BASELINE_FORMAT
  board_push(false, 1, js);
#else
  static uint8_t out[16384]; static size_t lens[200];
  size_t nf = vl_build_stream(VL_F_DATA, VL_F_END, (const uint8_t*)js, strlen(js), 239, out, sizeof out, lens, 200), off = 0;
  for (size_t i = 0; i < nf; i++) { ventunoLink.rxData(out + off, lens[i]); off += lens[i]; }
  for (int k = 0; k < 4; k++) ventunoLink.service();
#endif
}

static int64_t g_utc() { return 1796783990 + (int64_t)(g_os_ms) / 1000; }

int main() {
  system("rm -rf /tmp/osfs_tasksui && mkdir -p /tmp/osfs_tasksui/lfs /tmp/osfs_tasksui/sd shots");
  os_fs_set_root("/tmp/osfs_tasksui/lfs"); os_fs_set_sd_root("/tmp/osfs_tasksui/sd");
  os_set_utc_source(g_utc);
  lv_init(); lv_tick_set_cb(tick_cb);
  g_disp = lv_display_create(UX_W, UX_H);
  static uint8_t buf1[UX_W * 40 * 2], buf2[UX_W * 40 * 2];
  lv_display_set_buffers(g_disp, buf1, buf2, sizeof(buf1), LV_DISPLAY_RENDER_MODE_PARTIAL);
  lv_display_set_color_format(g_disp, LV_COLOR_FORMAT_RGB565); lv_display_set_flush_cb(g_disp, flush_cb);
  lv_indev_t* in = lv_indev_create(); lv_indev_set_type(in, LV_INDEV_TYPE_POINTER); lv_indev_set_read_cb(in, indev_read); lv_indev_set_scroll_throw(in, 8);
  static Mock mock; ux_set_backend(&mock); ux_theme_init(0); haptics.begin();
  OsBootCfg cfg{}; cfg.linkTransport = &g_radio; cfg.mic = &g_mic; cfg.fwVersion = "test";
  cfg.hooks.faceVisible = [] { return true; }; cfg.hooks.wakeScreen = [] {}; cfg.hooks.keepAwake = [] {}; cfg.hooks.writeUtc = [](int64_t) {};
  os_boot(cfg); step(300);
  osSecurity.setInitialPin("482915"); { OsUnlockChain c; c.begin(); c.submitPin("482915"); } step(500);
  EXPECT(osSecurity.unlocked(), "device unlocked");
  ventunoLink.onConnected(); step(100);
  push_snapshot(SNAP); step(600);
  EXPECT(count_tasks() == 2 && taskMirror.alarmCount() == 2, "snapshot committed");
  EXPECT(OsAppHost::launch(OsAppHost::find("tasks")), "tasks app opens"); step(900);
  shot("tasks01_list");

  printf("== tap toggles\n");
  g_radio.ops.clear();
  EXPECT(touch("Call Rao", 2, 60), "tap a task row");
  EXPECT(sent("task.done"), "tap sends task.done");

  printf("== long press on an alarm\n");
  EXPECT(touch("Reminders", 1, 60), "alarms tab");
  g_radio.ops.clear();
  int tasksBefore = count_tasks();
  EXPECT(touch("Morning meds", 2, 900), "long press the alarm row");
  EXPECT(find_label("Delete reminder?"), "asks about the ALARM");
  EXPECT(!sent("alarm.off") && !sent("alarm.on"), "releasing a long press does not also toggle");
  EXPECT(!find_label("ERASE"), "no ERASE EVERYTHING button");
  shot("tasks02_confirm_alarm");
  EXPECT(touch("Cancel", 1, 60), "cancel");
  EXPECT(!find_label("Delete reminder?") && taskMirror.alarmCount() == 2 && !sent("alarm.") && !sent("task."), "cancel changes nothing");
  touch("Morning meds", 2, 900);
#ifdef VL_BASELINE_FORMAT
  touch("ERASE", 1, 60);
#else
  { lv_obj_t* t = find_label("Delete reminder?");     // dialog children: title, subtitle, Delete, Cancel
    if (t) { lv_area_t ar; lv_refr_now(NULL); lv_obj_get_coords(lv_obj_get_child(lv_obj_get_parent(t), 2), &ar); tap((ar.x1 + ar.x2) / 2, (ar.y1 + ar.y2) / 2); step(500); } }
#endif
  EXPECT(sent("alarm.del"), "deleting an alarm sends alarm.del");
  EXPECT(!sent("task.del"), "deleting an alarm never sends task.del");
  EXPECT(count_tasks() == tasksBefore && taskMirror.alarmCount() == 1, "the alarm went, the tasks stayed");

  printf("== long press on a task\n");
  { int x, y; if (centre_of("Reminders", 1, &x, &y)) tap(x - 144, y); step(500); }     // the "Tasks" tab (the title also says Tasks)
  g_radio.ops.clear();
  int alarmsBefore = taskMirror.alarmCount(), before = count_tasks();
  EXPECT(touch("Pay bill", 2, 900), "long press the task row");
  EXPECT(find_label("Delete task?"), "asks about the TASK");
  EXPECT(!sent("task.done") && !sent("task.undone"), "releasing a long press does not also toggle");
  { lv_obj_t* t = find_label("Delete task?");
    if (t) {
#ifdef VL_BASELINE_FORMAT
      touch("ERASE", 1, 60);
#else
      lv_area_t a; lv_refr_now(NULL); lv_obj_get_coords(lv_obj_get_child(lv_obj_get_parent(t), 2), &a); tap((a.x1 + a.x2) / 2, (a.y1 + a.y2) / 2); step(500);
#endif
    } }
  EXPECT(sent("task.del") && !sent("alarm.del"), "deleting a task sends only task.del");
  EXPECT(count_tasks() == before - 1 && taskMirror.alarmCount() == alarmsBefore, "the task went, the alarms stayed");

#ifndef VL_BASELINE_FORMAT
  printf("== status and pull to refresh\n");
  EXPECT(find_label("pending"), "status line shows changes not yet confirmed");
  shot("tasks03_pending");
  step(3000); g_radio.ops.clear();                       // let the post-edit confirmation request go out first
  drag(205, 200, 205, 420, 320); up(); step(900);
  EXPECT(sent("\"want\"") && sent("widget.refresh"), "pull down on the list asks the board for a sync");
  g_radio.ops.clear();
  drag(205, 300, 205, 320, 120); up(); step(600);
  EXPECT(!sent("\"want\""), "a small drag does not sync");
  // the board confirms: its next snapshot reflects every edit
  push_snapshot("{\"v\":1,\"rev\":2,\"tasks\":[{\"id\":\"Ld326f87a6f8\",\"title\":\"Call Rao\",\"date\":\"2026-12-10\",\"time\":\"10:30\",\"done\":true}],"
                "\"alarms\":[{\"id\":\"r8\",\"label\":\"Gym\",\"kind\":\"weekly\",\"time\":\"18:00\",\"enabled\":false,\"next\":\"\"}]}");
  step(600);
  EXPECT(find_label("up to date") && !find_label("pending"), "confirmed changes clear the pending count");
  shot("tasks04_confirmed");
  printf("== long list keeps its scroll position\n");
  { std::string s = "{\"v\":1,\"rev\":3,\"tasks\":[";
    for (int i = 0; i < 14; i++) s += std::string(i ? "," : "") + "{\"id\":\"t" + std::to_string(i) + "\",\"title\":\"Item " + std::to_string(10 + i) + "\",\"date\":\"2026-12-10\",\"time\":\"10:00\",\"done\":false}";
    s += "],\"alarms\":[]}";
    push_snapshot(s.c_str()); step(600);
    lv_obj_t* list = lv_obj_get_parent(lv_obj_get_parent(lv_obj_get_parent(find_label("Item 10"))));
    lv_obj_scroll_to_y(list, 240, LV_ANIM_OFF); step(100);
    ventunoLink.setTaskDone("t12", true); step(600);
    list = lv_obj_get_parent(lv_obj_get_parent(lv_obj_get_parent(find_label("Item 10"))));
    EXPECT(lv_obj_get_scroll_y(list) == 240, "a change redraws without jumping to the top"); }
#endif
  printf("== add on the watch\n");
  auto key = [&](const char* want) -> bool {
    std::function<lv_obj_t*(lv_obj_t*)> rec = [&](lv_obj_t* r) -> lv_obj_t* {
      for (uint32_t i = 0; i < lv_obj_get_child_count(r); i++) { lv_obj_t* c = lv_obj_get_child(r, i);
        if (lv_obj_check_type(c, &lv_buttonmatrix_class)) return c;
        if (lv_obj_t* f = rec(c)) return f; }
      return nullptr; };
    lv_obj_t* m = rec(lv_screen_active()); if (!m) return false;
    lv_refr_now(NULL);
    lv_buttonmatrix_t* bm = (lv_buttonmatrix_t*)m;
    lv_area_t a; lv_obj_get_coords(m, &a);
    for (uint32_t i = 0; i < bm->btn_cnt; i++) if (!strcmp(lv_buttonmatrix_get_button_text(m, i), want)) {
      const lv_area_t& b = bm->button_areas[i];
      tap(a.x1 + (b.x1 + b.x2) / 2, a.y1 + (b.y1 + b.y2) / 2); step(200); return true; }
    printf("  (key '%s' not found)\n", want); return false; };
  push_snapshot(SNAP); step(400);
  os_home(); step(900); OsAppHost::launch(OsAppHost::find("tasks")); step(900);   // a fresh, unscrolled list
  { const int t0 = taskMirror.taskCount(), bt = taskMirror.boardTaskCount(); int a0 = 0;
    g_radio.ops.clear();
    EXPECT(touch("+ New task", 1, 60), "new task"); shot("tasks05_keyboard");
    EXPECT(key("M") && key("i") && key("l") && key("k"), "typing");
    shot("tasks06_typed");
    EXPECT(touch("Save", 1, 60), "save");
    OsTask nt; EXPECT(taskMirror.taskCount() == t0 + 1 && taskMirror.taskAt(0, &nt) && !strcmp(nt.title, "Milk") && TaskMirror::isLocal(nt.id), "task added");
    EXPECT(taskMirror.boardTaskCount() == bt && sent("\"op\":\"task.add\"") && sent("Milk"), "offered to the board at once");
    push_snapshot(SNAP); step(600);
    EXPECT(taskMirror.findTask(nt.id, nullptr), "survives a board snapshot");
    taskMirror.loadFromFlash(); EXPECT(taskMirror.findTask(nt.id, nullptr), "survives a reload from flash");
    a0 = taskMirror.alarmCount();
    EXPECT(touch("Reminders", 1, 60), "reminders tab");
    EXPECT(touch("+ New reminder", 1, 60), "new reminder");
    EXPECT(key("G") && key("o"), "typing");
    EXPECT(touch("Next", 1, 60), "next"); shot("tasks07_time");
    EXPECT(touch("Once", 1, 60), "daily");
    EXPECT(touch("Set", 1, 60), "set"); shot("tasks08_reminders");
    OsAlarmRec na; bool got = taskMirror.alarmAt(0, &na);
    EXPECT(taskMirror.alarmCount() == a0 + 1 && got && !strcmp(na.label, "Go") && na.repeat == OsRepeat::Daily && na.enabled && na.nextLocal > os_time_local_seconds(), "reminder added");
    EXPECT(sent("\"op\":\"alarm.add\"") && sent("\"label\":\"Go\""), "reminder offered to the board");
    taskMirror.rollReminders(na.nextLocal + 61);
    OsAlarmRec r2; taskMirror.findAlarm(na.id, &r2); EXPECT(r2.nextLocal == na.nextLocal + 86400, "daily reminder moves to the next day");
    g_radio.ops.clear();
    EXPECT(ventunoLink.deleteAlarm(na.id) && ventunoLink.deleteTask(nt.id) && taskMirror.alarmCount() == a0 && taskMirror.taskCount() == t0 && !sent("del"), "delete is local too"); }

  printf("%d passed, %d failed\n", g_ok, g_bad);
  return g_bad ? 1 : 0;
}
