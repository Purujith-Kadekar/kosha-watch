// Voice unlock, end to end on the real shell with a fake engine / verifier / mic. Built with OS_CFG_UNLOCK_VOICE=1.
//   make -f Makefile.unlock LVGL_DIR=/path/to/lvgl-9.2.2 -j4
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
#include "os/os_timers.h"
#include "os/os_util.h"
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
#include <malloc.h>
#include <unistd.h>
extern int os_pinpad_slot_of(int digit);

#include "harness_core.inc"
#include "mock_backend.inc"

struct FakeEngine : OsVoiceEngine {
  bool av = true, on = false, ready = true;
  bool listening() override { return ready; }
  int result = 0, starts = 0, stops = 0;
  bool available() override { return av; }
  void startListening(uint32_t) override { on = true; result = 0; starts++; }
  int poll() override { return on ? result : -1; }
  void stop() override { on = false; stops++; }
};
struct FakeSpk : OsSpeakerVerifier {
  bool en = false, good = true, finishOk = true; int samples = 0, erases = 0; size_t lastN = 0;
  bool enrolled() override { return en; }
  float score(const int16_t*, size_t) override { return 1; }
  float threshold() override { return 0.5f; }
  bool enrollSample(const int16_t*, size_t n) override { lastN = n; if (!good) return false; samples++; return true; }
  bool finishEnrollment() override { en = finishOk; return finishOk; }
  void erase() override { en = false; samples = 0; erases++; }
};
struct Mic : ToneMic {
  bool ok = true, feed = true;
  uint32_t t0 = 0; int given = 0;                        // delivers at the real rate, 16 samples per ms
  bool start() override { if (!ok) return false; on = true; t0 = os_millis(); given = 0; return true; }
  int read(int16_t* o, int mx) override {
    if (!on || !feed) return 0;
    int n = (int)(os_millis() - t0) * 16 - given; if (n > mx) n = mx; if (n <= 0) return 0;
    for (int i = 0; i < n; i++) o[i] = (int16_t)(9000 * ((i / 16) & 1 ? 1 : -1));
    given += n; return n;
  }
  void stop() override { on = false; }
};

static void swipe_up_home() { drag(205, 492, 205, 330, 260); up(); step(300); }          // bottom-edge swipe
static std::string snapshot(int rev) {
  return "{\"rev\":" + std::to_string(rev) + ",\"tasks\":[{\"id\":\"11\",\"title\":\"Pay electricity bill\",\"date\":\"2026-12-09\",\"time\":\"17:00\",\"done\":false},"
    "{\"id\":\"12\",\"title\":\"Call Dr. Rao about the report\",\"date\":\"2026-12-10\",\"time\":\"10:30\",\"done\":false},{\"id\":\"13\",\"title\":\"Renew passport appointment\",\"date\":\"2026-12-12\",\"time\":\"\",\"done\":false},"
    "{\"id\":\"14\",\"title\":\"Book flights to Pune\",\"date\":\"\",\"time\":\"\",\"done\":false},{\"id\":\"15\",\"title\":\"Submit expense report\",\"date\":\"2026-12-08\",\"time\":\"12:00\",\"done\":true}],"
    "\"alarms\":[{\"id\":\"7\",\"label\":\"Morning meds\",\"time\":\"08:00\",\"kind\":\"daily\",\"enabled\":true,\"next\":\"2026-12-09 08:30\"},"
    "{\"id\":\"8\",\"label\":\"Gym\",\"time\":\"18:00\",\"kind\":\"weekly\",\"enabled\":false,\"next\":\"\"}]}";
}
static int g_ok = 0, g_bad = 0;
#define EXPECT(c, msg) do { if (c) g_ok++; else { g_bad++; printf("  FAIL  %s   (%s) line %d\n", msg, #c, __LINE__); } } while (0)
static FakeRadio g_radio; static FakeEngine g_eng; static FakeSpk g_spk; static Mic g_mic;
static int64_t g_utcBase = 0; static uint32_t g_utcT0 = 0;
static int64_t utc_src() { return g_utcBase + (int64_t)(g_os_ms - g_utcT0) / 1000; }
static const char* PIN = "482915"; static const char* CODE = "7310582946";

static lv_obj_t* find_in(lv_obj_t* root, const char* text) {     // visible labels only
  for (uint32_t i = 0; i < lv_obj_get_child_count(root); i++) {
    lv_obj_t* c = lv_obj_get_child(root, i);
    if (lv_obj_has_flag(c, LV_OBJ_FLAG_HIDDEN)) continue;
    if (lv_obj_check_type(c, &lv_label_class) && strstr(lv_label_get_text(c), text)) return c;
    if (lv_obj_t* r = find_in(c, text)) return r;
  }
  return nullptr;
}
static bool on_screen(const char* t) { lv_obj_t* p = ux_nav_top(); return p && find_in(p, t); }
static void press(const char* text) {
  step(300);
  lv_obj_t* l = find_in(lv_layer_top(), text); if (!l) l = find_in(ux_nav_top(), text);
  if (!l) { g_bad++; printf("  FAIL  no button \"%s\"\n", text); return; }
  lv_obj_t* t = lv_obj_get_parent(l);
  lv_obj_scroll_to_view_recursive(t, LV_ANIM_OFF); lv_refr_now(nullptr);
  lv_area_t a; lv_obj_get_coords(t, &a); tap((a.x1 + a.x2) / 2, (a.y1 + a.y2) / 2); step(400);
}
static void pad_enter(const char* digits) {
  for (const char* c = digits; *c; c++) {
    int slot = os_pinpad_slot_of(*c - '0'); if (slot < 0) { g_bad++; printf("  FAIL  no pad\n"); return; }
    int col = slot <= 8 ? slot % 3 : 1, row = slot <= 8 ? slot / 3 : 3;
    tap(37 + col * 116 + 52, 226 + row * 68 + 28); step(60);
  }
  step(500);
}
static void lock() { os_lock_device(false); step(400); }
static void to_voice() { os_begin_unlock(); step(400); pad_enter(PIN); }
static bool locked_on_face() { return !osSecurity.unlocked() && os_on_face() && !g_eng.on; }

int main(int, char** argv) {
  if (!getenv("GLIBC_TUNABLES")) { setenv("GLIBC_TUNABLES", "glibc.malloc.tcache_count=0", 1); execv("/proc/self/exe", argv); }
  setvbuf(stdout, nullptr, _IONBF, 0);
  if (system("rm -rf /tmp/osfs_vu && mkdir -p /tmp/osfs_vu/lfs /tmp/osfs_vu/sd shots")) return 2;
  os_fs_set_root("/tmp/osfs_vu/lfs"); os_fs_set_sd_root("/tmp/osfs_vu/sd");
  g_utcBase = 1796783990 - 4 * 3600; g_utcT0 = 1000; os_set_utc_source(utc_src);
  lv_init(); lv_tick_set_cb(tick_cb);
  g_disp = lv_display_create(UX_W, UX_H);
  static uint8_t buf1[UX_W * 40 * 2], buf2[UX_W * 40 * 2];
  lv_display_set_buffers(g_disp, buf1, buf2, sizeof(buf1), LV_DISPLAY_RENDER_MODE_PARTIAL);
  lv_display_set_color_format(g_disp, LV_COLOR_FORMAT_RGB565); lv_display_set_flush_cb(g_disp, flush_cb);
  lv_indev_t* in = lv_indev_create(); lv_indev_set_type(in, LV_INDEV_TYPE_POINTER); lv_indev_set_read_cb(in, indev_read);
  static Mock mock; ux_set_backend(&mock); ux_theme_init(0); haptics.begin();
  OsBootCfg cfg{}; cfg.linkTransport = &g_radio; cfg.mic = &g_mic; cfg.fwVersion = "host";
  cfg.voiceEngine = &g_eng; cfg.speaker = &g_spk;
  cfg.hooks.faceVisible = [] { return true; }; cfg.hooks.wakeScreen = [] {}; cfg.hooks.keepAwake = [] {};
  cfg.hooks.writeUtc = [](int64_t u) { g_utcBase = u; g_utcT0 = g_os_ms; };
  os_boot(cfg); ventunoLink.setAdvertising(true); step(400);
  EXPECT(osSecurity.setInitialPin(PIN) == OsPinStatus::Ok, "PIN stored");

#if !OS_CFG_VOICE_SPEAKER
  printf("== wake word only (no voiceprint check)\n");
  unlockChain.setSpeakerVerifier(nullptr);                       // what the device has today
  to_voice(); EXPECT(osSecurity.unlocked() && g_eng.starts == 0, "off until switched on");
  lock();
  EXPECT(!os_vu_set_required(true, &g_eng, nullptr), "refused without a recovery code and tests");
  EXPECT(osRecovery.replace(CODE) == OsPinStatus::Ok, "recovery code stored");
  for (int i = 0; i < 3; i++) os_vu_practice_passed();
  EXPECT(os_vu_set_required(true, &g_eng, nullptr), "can be switched on with no voiceprint");
  to_voice(); EXPECT(!osSecurity.unlocked() && g_eng.on, "PIN alone does not unlock; mic listening");
  g_eng.ready = false; step(300); EXPECT(on_screen("Starting"), "says to wait while the model loads");
  g_eng.ready = true; step(300); EXPECT(on_screen("Listening"), "then listening");
  g_eng.result = 1; step(1200); EXPECT(osSecurity.unlocked() && !g_eng.on, "wake word opens it");
  lock(); to_voice(); g_eng.result = -1; step(600); EXPECT(!osSecurity.unlocked() && !g_eng.on, "a miss stays locked");
  EXPECT(on_screen("Voice engine error") && !on_screen("Not recognised"), "an early end is shown as a fault");
  press("Cancel"); EXPECT(locked_on_face(), "cancel");
  lock(); g_eng.av = false; to_voice(); EXPECT(!osSecurity.unlocked() && on_screen("Voice unavailable"), "no model: recovery code"); 
  press("Use recovery code"); pad_enter(CODE); step(400); EXPECT(osSecurity.unlocked(), "recovery code opens it"); g_eng.av = true;
  os_home(); step(300); os_voice_settings_open(); step(400); pad_enter(PIN); step(400);
  EXPECT(on_screen("Recovery code") && !on_screen("Enrol my voice") && !on_screen("Delete my voice"), "no voiceprint rows");
  printf("%d checks passed, %d failed\n", g_ok, g_bad);
  return g_bad ? 1 : 0;
#endif
  printf("== voice not set up: PIN only\n");
  to_voice(); step(400);
  EXPECT(osSecurity.unlocked() && g_eng.starts == 0, "PIN unlocks, mic never started");

  printf("== settings: PIN asked again, gating, enrolment\n");
  os_home(); step(300); OsAppHost::launch(OsAppHost::find("settings")); step(600);
  press("Voice unlock");
  EXPECT(on_screen("Enter PIN"), "settings asks for the PIN again");
  pad_enter(PIN);
  EXPECT(on_screen("Enrol my voice"), "voice menu"); shot("vu01_menu_new");
  press("Voice unlock"); EXPECT(!os_vu_required(), "cannot switch on before enrolment");
  press("Test"); EXPECT(on_screen("Enrol my voice"), "no test before enrolment");
  press("Enrol my voice"); shot("vu02_enrol");
  g_mic.ok = false; press("Start"); EXPECT(on_screen("Microphone unavailable") && !g_mic.on, "mic start failure"); g_mic.ok = true;
  g_mic.feed = false; press("Try again"); step(5000); EXPECT(on_screen("gave no audio") && !g_mic.on, "silent mic times out"); g_mic.feed = true;
  g_spk.good = false; press("Try again"); step(4000); EXPECT(on_screen("Too quiet") && !g_mic.on, "bad sample rejected"); g_spk.good = true;
  press("Try again"); os_screen_event(false); step(200); os_screen_event(true);
  EXPECT(!g_mic.on && on_screen("Stopped"), "screen off stops capture");
  press("Try again"); step(4000);
  EXPECT(g_spk.samples == 1 && g_spk.lastN == 48000 && !g_mic.on, "3 s sample at 16 kHz, mic off after it");
  for (int i = 1; i < 5; i++) { press("Next sample"); step(4000); }
  EXPECT(g_spk.en && g_spk.samples == 5 && !g_mic.on, "five samples then finished"); shot("vu03_enrol_done");
  press("Set recovery code"); shot("vu04_recovery_set");
  pad_enter(CODE); EXPECT(on_screen("Confirm code"), "confirm step"); pad_enter(CODE);
  EXPECT(osRecovery.usable() && on_screen("Recovery code"), "recovery code stored");
  { char raw[200]; int n = os_kv_get("osdev", "recovery", raw, sizeof raw); bool leak = false;
    for (int i = 0; i + 10 <= n; i++) if (!memcmp(raw + i, CODE, 10)) leak = true;
    EXPECT(n > 0 && !leak, "recovery code is stored hashed"); }
  press("Voice unlock"); EXPECT(!os_vu_required(), "still needs 3 practice unlocks");

  printf("== test (practice unlocks)\n");
  press("Test"); press("Start"); g_eng.result = -1; step(200); EXPECT(on_screen("Not recognised") && os_vu_practice() == 0, "a miss does not count");
  press("Try again"); step(9000); EXPECT(on_screen("Timed out") && !g_eng.on, "test window");
  const char* again = "Try again";
  for (int i = 0; i < 3; i++) { press(again); g_eng.result = 1; step(200); again = "Test again"; }
  EXPECT(os_vu_practice() == 3 && !g_eng.on, "three passes counted"); shot("vu05_test_passed");
  press("Test again"); os_home(); step(400); EXPECT(!g_eng.on, "Home during a test stops the engine");

  OsAppHost::launch(OsAppHost::find("settings")); step(600); press("Voice unlock"); pad_enter(PIN);
  press("Voice unlock"); EXPECT(os_vu_required(), "switched on after enrol + code + 3 passes"); shot("vu06_menu_on");

  printf("== PIN first, then voice; nothing reachable in between\n");
  lock(); EXPECT(locked_on_face(), "locked");
  int s0 = g_eng.starts;
  os_begin_unlock(); step(400); pad_enter("000000");
  EXPECT(g_eng.starts == s0 && !osSecurity.unlocked() && osSecurity.failCount() == 1, "wrong PIN never starts the mic");
  pad_enter(PIN);
  EXPECT(g_eng.starts == s0 + 1 && g_eng.on && !osSecurity.unlocked() && on_screen("Say: Hi ESP"), "listening, still locked");
  shot("vu07_listening");
  EXPECT(!OsAppHost::launch(OsAppHost::find("tasks")), "apps refuse to launch");
  os_face_open_app("notes"); os_open_launcher(); os_begin_unlock(); step(300);
  swipe_up_home();
  EXPECT(on_screen("Say: Hi ESP") && !osSecurity.unlocked() && OsAppHost::foreground() < 0 && g_eng.starts == s0 + 1, "no way past the listening page");
  g_eng.result = 1; step(150);
  EXPECT(!osSecurity.unlocked() && on_screen("Voice accepted") && !g_eng.on, "accepted state, mic already off"); shot("vu08_accepted");
  step(1200);
  EXPECT(osSecurity.unlocked() && ux_nav_depth() == 2 && !g_eng.on, "opens the launcher");

  printf("== the tapped button is remembered through the voice step\n");
  lock(); os_open_after_unlock("settings"); step(400); pad_enter(PIN);
  g_eng.result = 1; step(1500);
  { int i = OsAppHost::foreground(); EXPECT(osSecurity.unlocked() && i >= 0 && !strcmp(OsAppHost::app(i)->info().id, "settings"), "PIN + voice, then Settings opens"); }
  os_home(); step(600);
  lock(); os_open_after_unlock("settings"); step(400); pad_enter(PIN); os_alerts_dismiss(); step(600);   // voice step cancelled
  to_voice(); g_eng.result = 1; step(1500);
  EXPECT(osSecurity.unlocked() && OsAppHost::foreground() < 0, "a cancelled voice step forgets the target");

  printf("== not recognised / timed out / 3 tries\n");
  lock(); s0 = g_eng.starts; to_voice();
  g_eng.result = -1; step(200); EXPECT(on_screen("Not recognised") && on_screen("2 tries left"), "first miss"); shot("vu09_rejected");
  press("Retry"); step(9000); EXPECT(on_screen("Timed out") && on_screen("1 try left") && !g_eng.on, "timeout"); shot("vu10_timeout");
  press("Retry"); g_eng.result = -1; step(200);
  EXPECT(on_screen("No tries left") && !on_screen("Retry") && g_eng.starts == s0 + 3 && !osSecurity.unlocked(), "stops after 3"); shot("vu11_no_tries");
  press("Cancel"); EXPECT(locked_on_face(), "cancel");

  printf("== everything that interrupts listening\n");
  to_voice(); press("Cancel"); EXPECT(locked_on_face(), "Cancel while listening");
  to_voice(); os_alerts_dismiss(); step(300); EXPECT(locked_on_face(), "PWR");
  to_voice(); os_screen_event(false); step(100); EXPECT(locked_on_face(), "screen off"); os_screen_event(true);
  to_voice(); os_lock_device(true); step(600); EXPECT(locked_on_face(), "lock");
  to_voice(); drag(8, 250, 330, 250, 200); up(); step(600); EXPECT(locked_on_face(), "back swipe");
  to_voice(); g_eng.result = 1; step(100); os_screen_event(false); step(900); EXPECT(locked_on_face(), "screen off during 'accepted'"); os_screen_event(true);
  os_countdown().set(2000); os_countdown().start(os_millis()); to_voice(); step(2500);
  EXPECT(locked_on_face(), "Timer done alert");
  to_voice(); EXPECT(locked_on_face(), "PIN under a ringing alert does not leave the mic on");
  os_alerts_dismiss(); step(300);
  board_push(false, 1, snapshot(1)); step(300);
  to_voice(); g_utcBase = 1796783990 + 30 * 60; g_utcT0 = g_os_ms - 8000; step(4000);
  EXPECT(locked_on_face() && find_in(lv_layer_top(), "Dismiss"), "ringing alarm");
  press("Dismiss");

  printf("== recovery code\n");
  to_voice(); press("Use recovery code");
  EXPECT(!g_eng.on && on_screen("Recovery code") && !osSecurity.unlocked(), "mic off, still locked"); shot("vu12_recovery_pad");
  os_screen_event(false); step(100); os_screen_event(true); EXPECT(locked_on_face(), "screen off on the code pad");
  to_voice(); press("Use recovery code"); drag(8, 150, 330, 150, 200); up(); step(600); EXPECT(locked_on_face(), "back out of the code pad");
  to_voice(); press("Use recovery code"); pad_enter("1111111111"); EXPECT(!osSecurity.unlocked() && on_screen("Wrong code"), "wrong code");
  pad_enter(CODE); step(600); EXPECT(osSecurity.unlocked() && ux_nav_depth() == 2 && osRecovery.failCount() == 0, "right code opens");
  lock(); to_voice(); press("Use recovery code");
  for (int i = 0; i < 5; i++) pad_enter("1111111111");
  EXPECT(osRecovery.lockoutRemainingMs() > 0 && osSecurity.lockoutRemainingMs() == 0, "own lockout"); shot("vu13_recovery_locked");
  osRecovery.begin(); EXPECT(osRecovery.failCount() == 5 && osRecovery.lockoutRemainingMs() > 0, "lockout survives reboot");
  pad_enter(CODE); EXPECT(!osSecurity.unlocked(), "locked out");
  g_os_ms += 31000; step(500); pad_enter(CODE); step(600); EXPECT(osSecurity.unlocked(), "and it expires: no permanent lock-out");

  printf("== broken mic / model / voiceprint: never skipped\n");
  lock(); g_eng.av = false; s0 = g_eng.starts; to_voice();
  EXPECT(on_screen("Voice unavailable") && g_eng.starts == s0 && !osSecurity.unlocked() && !on_screen("Retry"), "unavailable engine"); shot("vu14_unavailable");
  press("Use recovery code"); pad_enter(CODE); step(600); EXPECT(osSecurity.unlocked(), "recovery works"); g_eng.av = true;
  lock(); g_spk.en = false; to_voice(); EXPECT(on_screen("Voice unavailable") && g_eng.starts == s0, "lost voiceprint"); press("Cancel"); g_spk.en = true;
  unlockChain.setVoiceEngine(nullptr); to_voice(); EXPECT(on_screen("Voice unavailable") && !osSecurity.unlocked(), "no engine at all"); press("Cancel");
  unlockChain.setVoiceEngine(&g_eng);
  to_voice(); g_eng.av = false; g_eng.result = -1; step(200); EXPECT(on_screen("Voice unavailable"), "engine dies while listening"); press("Cancel"); g_eng.av = true;
  os_kv_set("osvoice", "state", "x", 1); EXPECT(os_vu_required(), "damaged setting counts as ON");
  os_kv_set("osvoice", "state", "V1\1\3", 4);

  printf("== 100 lock/unlock cycles\n");
  auto cycle = [](int i) {
    to_voice();
    if (i % 3 == 0) { g_eng.result = 1; step(1400); }
    else if (i % 3 == 1) { os_voice_cancel(); step(200); }
    else { g_eng.result = -1; step(200); os_voice_cancel(); step(200); }
    EXPECT(!g_eng.on, "mic stopped after the cycle");
    EXPECT(osSecurity.unlocked() == (i % 3 == 0), "cycle result");
    if (osSecurity.unlocked()) lock();
  };
  for (int i = 0; i < 9; i++) cycle(i);
  step(5000); lv_mem_monitor_t a, b; lv_mem_monitor(&a); size_t h0 = mallinfo2().uordblks;
  for (int i = 0; i < 100; i++) cycle(i);
  step(5000); lv_mem_monitor(&b); size_t h1 = mallinfo2().uordblks;
  printf("   heap after 100 cycles: %+ld bytes, lv used %+ld\n", (long)h1 - (long)h0, (long)a.free_size - (long)b.free_size);
  EXPECT((long)h1 - (long)h0 < 2048 && (long)a.free_size - (long)b.free_size < 2048, "no heap growth");

  printf("== delete my voice\n");
  to_voice(); g_eng.result = 1; step(1400); os_home(); step(300);
  OsAppHost::launch(OsAppHost::find("settings")); step(600); press("Voice unlock"); pad_enter(PIN);
  press("Delete my voice"); press("DELETE");
  EXPECT(!os_vu_required() && !g_spk.en && !osRecovery.usable() && os_vu_practice() == 0, "all voice data gone");
  lock(); s0 = g_eng.starts; to_voice(); step(400); EXPECT(osSecurity.unlocked() && g_eng.starts == s0, "back to PIN only");

  printf("\nvoice unlock UI: %d passed, %d failed\n", g_ok, g_bad);
  return g_bad ? 1 : 0;
}
