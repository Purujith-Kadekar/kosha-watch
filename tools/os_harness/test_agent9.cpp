// Agent 9 checks: the real shell + apps on LVGL, driven by synthetic touch.  make -f Makefile.agent9 LVGL_DIR=... test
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
#include "os/os_timers.h"
#include "os/os_time.h"
#include "os/game2048.h"
#include "board_sim.h"
#include "os/os_port.h"
#include "haptic_manager.h"
#include <vector>
#include <string>
#include <string.h>
#include <stdio.h>
#include <functional>
#include <stdlib.h>
#include <unistd.h>
#include <malloc.h>
extern int os_pinpad_slot_of(int digit);

#include "harness_core.inc"
#include "mock_backend.inc"

static int g_ok = 0, g_bad = 0, g_wakes = 0;
#define EXPECT(c, msg) do { if (c) { g_ok++; } else { g_bad++; printf("  FAIL  %s   (%s)\n", msg, #c); } } while (0)
static Mock* g_mock; static FakeRadio g_radio; static ToneMic g_mic;
static int64_t utc_src() { return 1796783990 + (int64_t)g_os_ms / 1000; }

static void step_dark(int ms) { for (int t = 0; t < ms; t += 20) { g_os_ms += 20; os_service(); os_ui_tick(); } }   // panel off: the LVGL task does not run
static lv_obj_t* find_label(const char* text) {
  std::function<lv_obj_t*(lv_obj_t*)> rec = [&](lv_obj_t* root) -> lv_obj_t* {
    for (uint32_t i = 0; i < lv_obj_get_child_count(root); i++) { lv_obj_t* c = lv_obj_get_child(root, i);
      if (lv_obj_has_flag(c, LV_OBJ_FLAG_HIDDEN)) continue;
      if (lv_obj_check_type(c, &lv_label_class) && !strcmp(lv_label_get_text(c), text)) return c;
      if (lv_obj_t* r = rec(c)) return r; } return nullptr; };
  if (lv_obj_t* r = rec(lv_layer_top())) return r; return rec(lv_screen_active());
}
static lv_obj_t* on_top(const char* text) {            // only the page that is on screen (lower pages hold the same words)
  std::function<lv_obj_t*(lv_obj_t*)> rec = [&](lv_obj_t* root) -> lv_obj_t* {
    for (uint32_t i = 0; i < lv_obj_get_child_count(root); i++) { lv_obj_t* c = lv_obj_get_child(root, i);
      if (lv_obj_check_type(c, &lv_label_class) && !strcmp(lv_label_get_text(c), text)) return c;
      if (lv_obj_t* r = rec(c)) return r; } return nullptr; };
  return rec(ux_nav_top());
}
static void pad_enter(const char* pin) {
  for (const char* c = pin; *c; c++) { int slot = os_pinpad_slot_of(*c - '0'); if (slot < 0) { printf("  (no pad)\n"); return; }
    int col = slot <= 8 ? slot % 3 : 1, row = slot <= 8 ? slot / 3 : 3; tap(37 + col * 116 + 52, 226 + row * 68 + 28); step(60); }
  step(500);
}
static bool launch(const char* id) { bool ok = OsAppHost::launch(OsAppHost::find(id)); step(500); return ok; }
static void home() { os_home(); step(400); }
static bool fg_is(const char* id) { return OsAppHost::foreground() >= 0 && !strcmp(OsAppHost::app(OsAppHost::foreground())->info().id, id); }
static void swipe(int x0, int y0, int x1, int y1, int ms) { drag(x0, y0, x1, y1, ms); up(); step(400); }

static int g_inval = 0;
static int redraws(int ms) { step(1200); g_inval = 0; step(ms); return g_inval; }

// ── 2048 helpers ──
static void seed2048(const int e[16], uint32_t score) {
  uint8_t b[20]; for (int i = 0; i < 16; i++) b[i] = (uint8_t)e[i]; memcpy(b + 16, &score, 4); os_kv_set("g2048", "state", b, 20);
}
static bool load2048(uint8_t b[16], uint32_t* score) {
  uint8_t r[20]; if (os_kv_get("g2048", "state", r, sizeof r) != 20) return false; memcpy(b, r, 16); memcpy(score, r + 16, 4); return true;
}
static int tiles(const uint8_t* b) { int n = 0; for (int i = 0; i < 16; i++) n += b[i] != 0; return n; }
// one swipe from a known board (two 2s in the top row); returns true if they merged
static bool swipe_merges(int x0, int y0, int x1, int y1, int ms, int wantCell, uint32_t wantScore) {
  static const int START[16] = {1, 1, 0, 0};
  seed2048(START, 0);
  if (!launch("2048")) return false;
  swipe(x0, y0, x1, y1, ms);
  bool stillIn = fg_is("2048");
  home();
  uint8_t b[16] = {0}; uint32_t s = 0; load2048(b, &s);
  return stillIn && s == wantScore && (wantCell < 0 || b[wantCell] == 2);
}

int main(int argc, char** argv) {
  (void)argc; (void)argv;
  system("rm -rf /tmp/osfs_a9 && mkdir -p /tmp/osfs_a9/lfs /tmp/osfs_a9/sd shots");
  os_fs_set_root("/tmp/osfs_a9/lfs"); os_fs_set_sd_root("/tmp/osfs_a9/sd");
  os_set_utc_source(utc_src);
  lv_init(); lv_tick_set_cb(tick_cb);
  g_disp = lv_display_create(UX_W, UX_H);
  static uint8_t buf1[UX_W * 40 * 2], buf2[UX_W * 40 * 2];
  lv_display_set_buffers(g_disp, buf1, buf2, sizeof(buf1), LV_DISPLAY_RENDER_MODE_PARTIAL);
  lv_display_set_color_format(g_disp, LV_COLOR_FORMAT_RGB565); lv_display_set_flush_cb(g_disp, flush_cb);
  lv_display_add_event_cb(g_disp, [](lv_event_t*) { g_inval++; }, LV_EVENT_INVALIDATE_AREA, nullptr);
  lv_indev_t* in = lv_indev_create(); lv_indev_set_type(in, LV_INDEV_TYPE_POINTER); lv_indev_set_read_cb(in, indev_read); lv_indev_set_scroll_throw(in, 8);
  static Mock mock; g_mock = &mock; ux_set_backend(&mock); ux_theme_init(0);
  haptics.begin();
  OsBootCfg cfg{}; cfg.linkTransport = &g_radio; cfg.mic = &g_mic; cfg.fwVersion = "7.0-host";
  cfg.hooks.faceVisible = [] { return true; }; cfg.hooks.wakeScreen = [] { g_wakes++; }; cfg.hooks.keepAwake = [] {}; cfg.hooks.writeUtc = [](int64_t) {};
  os_boot(cfg);
  step(300);
  swipe(205, 470, 205, 280, 300); step(200); pad_enter("482915"); pad_enter("482915"); step(600);
  EXPECT(osSecurity.unlocked(), "unlocked");

  printf("== 2048\n");
  // board cells: x = 57 + col*76 .. +68, y = 156 + row*76 .. +68
  EXPECT(swipe_merges(150, 200, 330, 200, 160, 3, 4), "swipe right merges to the right column");
  EXPECT(swipe_merges(330, 200, 150, 200, 160, 0, 4), "swipe left merges to the left column");
  EXPECT(swipe_merges(60, 200, 300, 200, 160, 3, 4), "right swipe starting on the first column moves tiles, does not go Back");
  EXPECT(swipe_merges(150, 200, 290, 200, 640, 3, 4), "slow swipe (140 px in 640 ms) is still a swipe");
  { static const int V[16] = {1, 0, 0, 0, 1}; seed2048(V, 0); launch("2048"); swipe(200, 200, 200, 400, 200); home();
    uint8_t b[16]; uint32_t s = 0; EXPECT(load2048(b, &s) && s == 4 && b[12] == 2, "swipe down merges into the bottom row");
    seed2048(V, 0); launch("2048"); swipe(200, 400, 200, 220, 200); EXPECT(fg_is("2048"), "swipe up on the board stays in the game"); home();
    EXPECT(load2048(b, &s) && s == 4 && b[0] == 2, "swipe up merges into the top row"); }
  { static const int V[16] = {3, 0, 0, 0, 0, 4}; seed2048(V, 120); os_kv_set_u32("g2048", "best", 900);
    launch("2048"); step(200); EXPECT(find_label("8") && find_label("16") && find_label("120") && find_label("900"), "saved board, score and best are restored"); shot("a9_2048_restored");
    home(); uint8_t b[16]; uint32_t s = 0; EXPECT(load2048(b, &s) && s == 120 && tiles(b) == 2 && b[0] == 3 && b[5] == 4, "leaving without a move keeps the state");
    launch("2048"); swipe(150, 300, 330, 300, 160); step(2600); EXPECT(load2048(b, &s) && b[3] == 3, "an unfinished game is flushed while the app is still open (power-off safety)"); home(); }
  { seed2048((const int[16]){0}, 0); launch("2048"); home(); uint8_t b[16]; uint32_t s; EXPECT(load2048(b, &s) && tiles(b) == 2, "a corrupt empty board starts a new game"); }
  { launch("2048"); EXPECT(redraws(3000) == 0, "idle 2048 redraws nothing"); home(); }

  printf("== clock\n");
  EXPECT(launch("clock"), "clock");
  { int n = redraws(2000); printf("  idle stopwatch tab: %d invalidations in 2 s\n", n); EXPECT(n == 0, "idle stopwatch tab redraws nothing"); }
  tap_label("Start"); { int n = redraws(1000); printf("  running stopwatch: %d invalidations/s\n", n); EXPECT(n > 0 && n <= 70, "running stopwatch redraws only the digits"); }
  for (int i = 0; i < 22; i++) { tap_label("Lap"); }
  EXPECT(os_stopwatch().lapNumber(os_stopwatch().laps() - 1) == 22, "lap numbers keep counting past the 20 kept");
  tap_label("Stop"); tap_label("Timer"); step(200); tap_label("1m"); step(100);
  { int n = redraws(2000); EXPECT(n == 0, "idle timer tab redraws nothing"); }
  tap_label("Start"); { int n = redraws(3000); printf("  running timer: %d invalidations in 3 s\n", n); EXPECT(n > 0 && n <= 12, "running timer redraws about once a second"); }
  home();
  EXPECT(os_countdown().running(), "timer keeps running after the app closes");

  printf("== timer expires: app closed, screen off, device locked\n");
  os_lock_device(false); step(1000);
  { int w = g_wakes; uint32_t left = os_countdown().remaining(os_millis()); step_dark((int)left - 500); EXPECT(os_countdown().running(), "not early");
    step_dark(1000); EXPECT(!os_countdown().running() && os_countdown().remaining(os_millis()) == 0, "finished");
    EXPECT(g_wakes > w, "screen is woken"); EXPECT(find_label("Stop") && lv_obj_get_child_count(lv_layer_top()) > 0, "alert is up over the lock face"); }
  step(100); shot("a9_timer_done");
  swipe(205, 470, 205, 280, 300); pad_enter("482915"); step(300);
  EXPECT(osSecurity.unlocked() && find_label("Stop"), "the PIN pad still works under the alert, which stays up");
  { int w = g_wakes; step(12000); EXPECT(g_wakes >= w + 2, "the alert keeps re-lighting the screen until stopped"); }
  tap_label("Stop"); step(5000);
  EXPECT(!find_label("Timer done"), "Stop dismisses the alert");
  os_countdown().set(2000); os_countdown().start(os_millis()); step(3000);
  EXPECT(find_label("Timer done") != nullptr, "a second countdown alerts again"); step(61000);
  EXPECT(!find_label("Stop"), "an unattended alert stops after a minute");
  os_countdown().set(2000); os_countdown().start(os_millis()); step(5000);
  step(2500); os_lock_device(false); step(600);
  EXPECT(!find_label("Stop"), "locking the watch silences a showing alert");
  { CountdownTimer t; t.set(1000); t.start(5000); t.pause(6000); EXPECT(t.running() && t.takeFired(6000) && t.takeAlert() && !t.takeAlert(), "a Pause tap at zero cannot swallow the alert");
    CountdownTimer u; u.set(1000); u.start(5000); EXPECT(u.remaining(4999) == 1000 && !u.takeFired(4999), "a stale `now` from the other task does not fire the timer"); }

  printf("== settings\n");
  swipe(205, 470, 205, 280, 300); pad_enter("482915"); step(600); home();
  EXPECT(launch("settings"), "settings");
  EXPECT(!find_label("Display and vault"), "no vault settings row outside the vault");
  tap_label("Display"); step(600); shot("a9_display");
  tap_label("5 s"); EXPECT(mock.timeoutMs == 5000, "5 s"); tap_label("10 s"); EXPECT(mock.timeoutMs == 10000, "10 s");
  tap_label("30 s"); EXPECT(mock.timeoutMs == 30000, "30 s"); tap_label("15 s"); EXPECT(mock.timeoutMs == 15000, "15 s");
  tap_label("Always-on"); EXPECT(!mock.aod, "AOD off"); tap_label("Always-on"); EXPECT(mock.aod, "AOD on");
  EXPECT(os_flip_wake_enabled(), "flip to wake defaults on");
  tap_label("Flip to wake"); EXPECT(!os_flip_wake_enabled() && os_kv_get_u32("os", "flipwake", 9) == 0, "flip to wake off and persisted");
  tap_label("12-hour"); EXPECT(mock.t12, "12-hour"); tap_label("Vibration"); EXPECT(!mock.hapt, "vibration off"); tap_label("Vibration");
  tap_label("+", 1); EXPECT(mock.tzMin == 360, "time zone +30 min");
  ux_nav_pop(); step(500);
  tap_label("Forget paired"); step(500); EXPECT(!find_label("Display and vault"), "link page not open yet");
  tap_label("Device PIN"); step(600); pad_enter("482915"); step(600); pad_enter("135790"); pad_enter("135790"); step(900);
  EXPECT(fg_is("settings") && osSecurity.verify("135790").status == OsPinStatus::Ok, "change PIN from Settings works end to end");
  home();

  printf("== PIN record\n");
  { OsSecurity& S = osSecurity;
    S.lockNow(); for (int i = 0; i < 5; i++) S.verify("000000");
    EXPECT(S.lockoutRemainingMs() > 0, "locked out after 5");
    S.begin(); EXPECT(S.lockoutRemainingMs() <= 30000, "a reboot never extends the lockout past the penalty (RTC set back)");
    g_os_ms += 31000; EXPECT(S.lockoutRemainingMs() == 0, "expires");
    g_os_ms += 0x80000000u; EXPECT(S.lockoutRemainingMs() == 0, "millis() wrap does not revive an old lockout");
    os_kv_set("osdev", "pin", "garbage", 7); EXPECT(!S.begin() && S.pinSet(), "damaged record: still reports a PIN");
    EXPECT(S.verify("135790").status == OsPinStatus::StorageError && S.setInitialPin("111111") == OsPinStatus::StorageError, "damaged record fails closed");
    os_kv_del("osdev", "pin"); EXPECT(!S.begin() && !S.pinSet(), "no record = first run"); }

  printf("== mode info page\n");
  { size_t a, b;
    ux_nav_set_root(ux_list_page()); step(600);
    EXPECT(ux_list_alive() && ux_nav_depth() == 1, "vault list up");
    for (int i = 0; i < 3; i++) { g_mock->m = UxMode::DASHBOARD; ux_modeinfo_sync(g_mock->m); step(300); g_mock->m = UxMode::BLE; ux_modeinfo_sync(g_mock->m); step(400); }
    a = mallinfo2().uordblks;
    int shown = 0, closed = 0;
    for (int i = 0; i < 20; i++) {
      UxMode m = (i & 1) ? UxMode::DASHBOARD : UxMode::AP; g_mock->m = m;
      ux_modeinfo_sync(m); step(300);                      // under 500 ms: the page timers have not fired
      shown += ux_modeinfo_open(m) && ux_nav_depth() == 2;
      g_mock->m = UxMode::BLE; ux_modeinfo_sync(UxMode::BLE); step(400);
      closed += !ux_modeinfo_open(m) && ux_nav_depth() == 1;
    }
    b = mallinfo2().uordblks;
    EXPECT(shown == 20 && closed == 20, "20 on/off cycles: page up while the mode runs, gone after");
    printf("   host heap after warm-up %zu, after 20 cycles %zu\n", a, b);
    EXPECT(b < a + 4096, "no heap growth over 20 page cycles");
    g_mock->m = UxMode::AP; ux_modeinfo_sync(UxMode::AP); step(300);
    ux_nav_pop(); step(400); EXPECT(!ux_modeinfo_open(UxMode::AP), "swiped away");
    ux_modeinfo_sync(UxMode::AP); step(300); EXPECT(ux_modeinfo_open(UxMode::AP) && ux_nav_depth() == 2, "and brought back while AP runs");
    step(900);                                             // the AP stub reports !isActive(): the idle auto-stop path
    EXPECT(g_mock->m == UxMode::BLE, "page asks for BLE when AP stopped itself");
    ux_modeinfo_sync(g_mock->m); step(400); EXPECT(ux_nav_depth() == 1 && !ux_modeinfo_open(UxMode::AP), "stale AP page closed");
    g_mock->m = UxMode::AP; ux_modeinfo_sync(UxMode::AP); step(300); ux_nav_push(ux_qr_page("s", "password")); step(400);
    g_mock->m = UxMode::BLE; for (int i = 0; i < 3; i++) { ux_modeinfo_sync(UxMode::BLE); step(400); }
    EXPECT(ux_nav_depth() == 1 && ux_list_alive(), "QR and info page both close, the vault list stays"); }

  printf("\nAgent 9 harness: %d checks passed, %d failed\n", g_ok, g_bad);
  return g_bad ? 1 : 0;
}
