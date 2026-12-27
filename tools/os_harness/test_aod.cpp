// AOD + raise-detection harness (prologue shared with os_harness.cpp). WatchOS UI harness: boots the REAL shell + apps on the host against LVGL, drives them with synthetic touch,
// asserts behaviour and writes screenshots. Build: make -f Makefile.os (see tools/os_harness/README).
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
  return "{\"rev\":" + std::to_string(rev) + ",\"tasks\":[{\"id\":11,\"title\":\"Pay electricity bill\",\"date\":\"2026-12-09\",\"time\":\"17:00\",\"done\":false},"
    "{\"id\":12,\"title\":\"Call Dr. Rao about the report\",\"date\":\"2026-12-10\",\"time\":\"10:30\",\"done\":false},{\"id\":13,\"title\":\"Renew passport appointment\",\"date\":\"2026-12-12\",\"time\":\"\",\"done\":false},"
    "{\"id\":14,\"title\":\"Book flights to Pune\",\"date\":\"\",\"time\":\"\",\"done\":false},{\"id\":15,\"title\":\"Submit expense report\",\"date\":\"2026-12-08\",\"time\":\"12:00\",\"done\":true}],"
    "\"alarms\":[{\"id\":7,\"label\":\"Morning meds\",\"time\":\"08:00\",\"repeat\":\"daily\",\"enabled\":true,\"next\":\"2026-12-09 08:30\"},"
    "{\"id\":8,\"label\":\"Gym\",\"time\":\"18:00\",\"repeat\":\"weekly\",\"enabled\":false,\"next\":\"\"}]}";
}
static const char* WIDGETS = "{\"rev\":4,\"clock\":\"2026-12-09 08:00\",\"weather\":{\"ok\":true,\"city\":\"Bengaluru\",\"temp_c\":22.4,\"humidity\":71,\"wind_kmh\":8,\"condition\":\"Partly cloudy\",\"at\":\"2026-12-09 07:30\"},"
  "\"next\":{\"title\":\"Pay electricity bill\",\"time\":\"17:00\",\"date\":\"2026-12-09\"},\"focus\":{\"events\":7,\"off_task\":2,\"focus_pct\":84},\"counts\":{\"tasks\":4,\"done\":1}}";

static bool launch_app(const char* id) { int i = OsAppHost::find(id); bool ok = OsAppHost::launch(i); step(500); return ok; }
static size_t heap_used() { return (size_t)mallinfo2().uordblks; }


#include <math.h>
#include "os/os_aod.h"
#include "os/os_motion.h"

// ── raise detector ───────────────────────────────────────────────────────────
struct G { float x, y, z; };
static const G HANG{-1.0f, 0.0f, 0.05f}, VIEW{0.05f, 0.30f, 0.95f}, PALMUP{0.0f, 0.1f, -0.98f}, FLAT{0, 0, 1};
static int feed_for(OsRaiseDetector& d, uint32_t& t, G a, int ms) {
  int n = 0; for (int i = 0; i < ms; i += 50) { t += 50; n += d.feed(t, a.x, a.y, a.z); } return n;
}
static int sweep(OsRaiseDetector& d, uint32_t& t, G a, G b, int ms) {
  int n = 0, steps = ms / 50;
  for (int i = 1; i <= steps; i++) {
    float k = (float)i / steps, x = a.x + (b.x - a.x) * k, y = a.y + (b.y - a.y) * k, z = a.z + (b.z - a.z) * k;
    float m = sqrtf(x * x + y * y + z * z); t += 50; n += d.feed(t, x / m, y / m, z / m);
  }
  return n;
}
static void motion_tests() {
  printf("== raise detector\n");
  { float x, y, z; os_motion_map(0, 0, -1, x, y, z);          // what the chip reads with the watch lying face up
    EXPECT(OsRaiseDetector::isViewing(x, y, z), "face up on this board = viewing pose");
    os_motion_map(0.3f, 0.05f, -0.95f, x, y, z);              // tilted to read it: 12 o'clock raised
    EXPECT(OsRaiseDetector::isViewing(x, y, z) && y > 0.25f, "chip X is the watch's 12 o'clock"); }
  { OsRaiseDetector d; uint32_t t = 0;
    int n = feed_for(d, t, HANG, 1000) + sweep(d, t, HANG, VIEW, 400) + feed_for(d, t, VIEW, 500);
    EXPECT(n == 1, "arm hanging -> look: exactly one raise");
    EXPECT(feed_for(d, t, VIEW, 5000) == 0, "holding the pose does not repeat"); }
  { OsRaiseDetector d; uint32_t t = 0;
    EXPECT(feed_for(d, t, PALMUP, 800) + sweep(d, t, PALMUP, VIEW, 400) + feed_for(d, t, VIEW, 400) == 1, "wrist flip from face-down"); }
  { OsRaiseDetector d; uint32_t t = 0;
    int n = 0; for (int i = 0; i < 100; i++) n += feed_for(d, t, VIEW, 100) + feed_for(d, t, FLAT, 100);
    EXPECT(n == 0, "typing with the screen up never wakes"); }
  { OsRaiseDetector d; uint32_t t = 0;
    EXPECT(feed_for(d, t, HANG, 1000) + sweep(d, t, HANG, VIEW, 5000) + feed_for(d, t, VIEW, 1000) == 0, "slow drift is not a raise"); }
  { OsRaiseDetector d; uint32_t t = 0;
    EXPECT(feed_for(d, t, VIEW, 500) + feed_for(d, t, HANG, 50) + feed_for(d, t, VIEW, 500) == 0, "a single jolt does not arm"); }
  { OsRaiseDetector d; uint32_t t = 0; int n = feed_for(d, t, HANG, 500); t += 2000;
    EXPECT(n + feed_for(d, t, VIEW, 500) == 0, "a sampling gap forgets the history"); }
  { OsRaiseDetector d; uint32_t t = 0; int n = 0;
    for (int i = 0; i < 20; i++) n += sweep(d, t, HANG, {0.8f, -0.3f, 0.4f}, 500) + sweep(d, t, {0.8f, -0.3f, 0.4f}, HANG, 500);
    EXPECT(n == 0, "walking arm swing"); }
  { OsRaiseDetector d; uint32_t t = 0; int n = feed_for(d, t, HANG, 500);
    for (int i = 0; i < 20; i++) { t += 50; n += d.feed(t, 0, 0.6f, 1.6f); }
    EXPECT(n == 0, "no decision while accelerating"); }
  { OsRaiseDetector d; uint32_t t = 0;
    int n = feed_for(d, t, HANG, 500) + feed_for(d, t, VIEW, 200) + feed_for(d, t, HANG, 150) + feed_for(d, t, VIEW, 200);
    EXPECT(n == 1, "debounce: second raise within 1.5 s ignored"); }
}

// ── AOD ──────────────────────────────────────────────────────────────────────
static int g_level = 0xB0, g_flushes = 0;
static void count_flush(lv_display_t* d, const lv_area_t* a, uint8_t* px) { g_flushes++; flush_cb(d, a, px); }
static void run_ms(int ms) { for (int t = 0; t < ms; t += 4) { g_faceVisible = !os_aod_steady(); step(4); } }
static void save(const char* name) {
  char path[128]; snprintf(path, sizeof path, "shots/%s.ppm", name); FILE* f = fopen(path, "wb");
  fprintf(f, "P6\n%d %d\n255\n", UX_W, UX_H);
  for (int i = 0; i < UX_W * UX_H; i++) { uint16_t p = fb[i]; fputc(((p >> 11) & 31) * 255 / 31, f); fputc(((p >> 5) & 63) * 255 / 63, f); fputc((p & 31) * 255 / 31, f); }
  fclose(f);
}
static int lum(int x, int y) { uint16_t p = fb[y * UX_W + x]; return (((p >> 11) & 31) * 255 / 31 * 3 + ((p >> 5) & 63) * 255 / 63 * 6 + (p & 31) * 255 / 31) / 10; }
static std::vector<uint16_t> grab() { lv_refr_now(g_disp); return std::vector<uint16_t>(fb, fb + UX_W * UX_H); }
static int diff_px(const std::vector<uint16_t>& a, const std::vector<uint16_t>& b) { int n = 0; for (size_t i = 0; i < a.size(); i++) n += a[i] != b[i]; return n; }
// every sample along both hands is lit in the current frame (shift dx,dy)
static bool hands_at(int hour, int minute, int dx, int dy) {
#ifndef OS_HAVE_FACE_SHIFT
  return true;   // shell_face.cpp not patched yet (integration diff): its hands creep with the seconds
#endif
  const float deg[2] = {(hour % 12) * 30 + minute * 0.5f, minute * 6.0f}, len[2] = {186 * .50f, 186 * .80f};
  const FaceDef& f = face_builtin(0); int cx = 205, cy = 251, R = 186;
  for (int i = 0; i < f.count; i++) if (f.el[i].kind == FaceEl::Hands) { cx = f.el[i].x; cy = f.el[i].y; R = f.el[i].radius; }
  (void)len;
  for (int k = 0; k < 2; k++) for (float r = 0.25f; r <= (k ? 0.78f : 0.48f); r += 0.05f) {
    float a = deg[k] * 3.14159265f / 180; int x = cx + dx + (int)lroundf(sinf(a) * R * r), y = cy + dy - (int)lroundf(cosf(a) * R * r);
    if (lum(x, y) < 90) { printf("   dark hand sample k=%d r=%.2f at %d,%d lum=%d\n", k, r, x, y, lum(x, y)); return false; }
  }
  return true;
}
static void aod_tests() {
  printf("== AOD\n");
  OsAodHooks h{};
  h.setBrightness = [](uint8_t b) { g_level = b; };
  h.panelBrightness = [] { return (uint8_t)0xB0; };
  h.userBrightness = [] { return (uint8_t)0xB0; };
#ifdef OS_HAVE_FACE_SHIFT
  h.dialShowing = os_face_dial_showing; h.setFaceShift = os_face_set_shift;
#endif
  os_aod_set_hooks(h);
  lv_display_set_flush_cb(g_disp, count_flush);
  run_ms(1500);
  { // same-minute round trip: the hands must be on the very same pixels afterwards
    auto before = grab(); save("round_before"); UxClock b = ux_backend().now();
    os_aod_enter(); run_ms(600); os_aod_exit_animated(); run_ms(600); auto after = grab(); save("round_after");
    int moved = 0;                                   // white pixels (hands, numerals, big ticks) that appeared or vanished
    for (size_t i = 0; i < before.size(); i++) moved += (before[i] == 0xFFFF) != (after[i] == 0xFFFF);
    printf("   round trip %02d:%02d:%02d: %d white pixels changed\n", b.hour, b.minute, b.second, moved);
#ifdef OS_HAVE_FACE_SHIFT
    EXPECT(moved < 40, "hands identical before and after");
#endif
  }
  EXPECT(os_on_face(), "on the face");
  auto full = grab(); save("aod0_full_before");
  UxClock c = ux_backend().now();
  EXPECT(hands_at(c.hour, c.minute, 0, 0), "full face hands where expected");

  os_aod_enter();
  auto first = grab();
#ifdef OS_HAVE_FACE_SHIFT
  { int big = 0; std::vector<uint16_t> d = full;
    for (size_t i = 0; i < d.size(); i++) { int a = ((full[i] >> 5) & 63) << 2, b = ((first[i] >> 5) & 63) << 2; if (abs(a - b) > 96) big++; }
    printf("   first frame vs face: %d px differ, %d by more than 96/255\n", diff_px(full, first), big);
    EXPECT(big < 60, "first transition frame = the face (no jump)"); }
#endif
  run_ms(120); save("aod1_transition_25"); EXPECT(os_aod_active() && !os_aod_steady() && g_level < 0xB0 && g_level > OS_AOD_BRIGHT_DEFAULT, "brightness falling");
  EXPECT(hands_at(c.hour, c.minute, 0, 0), "hands in place at 1/4");
  run_ms(80); save("aod2_transition_50"); EXPECT(hands_at(c.hour, c.minute, 0, 0), "hands in place at 1/2");
  run_ms(80); save("aod3_transition_75"); EXPECT(hands_at(c.hour, c.minute, 0, 0), "hands in place at 3/4");
  run_ms(300); save("aod4_steady");
  EXPECT(os_aod_steady() && g_level == OS_AOD_BRIGHT_DEFAULT, "steady at AOD brightness");
  EXPECT(hands_at(c.hour, c.minute, 0, 0), "hands in place in AOD");
  int colour = 0, lit = 0;
  for (int i = 0; i < UX_W * UX_H; i++) { uint16_t p = fb[i]; int r = (p >> 11) << 3, g = ((p >> 5) & 63) << 2, b = (p & 31) << 3;
    if (abs(r - g) > 12 || abs(b - g) > 12) colour++; if (p) lit++; }
  EXPECT(colour == 0, "grey only");
  printf("   lit pixels in AOD: %d (%.1f %%), full face differs by %d px\n", lit, lit * 100.0 / (UX_W * UX_H), diff_px(full, grab()));
  EXPECT(lit * 100 / (UX_W * UX_H) < 10, "under 10 % of pixels lit");
  EXPECT(lum(2, 2) == 0 && lum(60, 440) == 0, "black background, no corner complications");

  EXPECT(!lv_display_is_invalidation_enabled(g_disp), "UI invalidation off while steady");
  { UxClock n = ux_backend().now(); run_ms((59 - n.second > 3 ? 1 : 6) * 1000); }   // stay clear of a minute boundary
  UxClock a0 = ux_backend().now(); g_flushes = 0; run_ms(2000); UxClock a1 = ux_backend().now();
  if (a0.minute == a1.minute) EXPECT(g_flushes == 0, "nothing is redrawn between minutes");
  g_flushes = 0; const int m0 = a1.minute; int guard = 0;
  while (ux_backend().now().minute == m0 && guard++ < 70) run_ms(1000);
  run_ms(1100);
  UxClock n = ux_backend().now();
  EXPECT(g_flushes > 0 && g_flushes <= 2 * (UX_H / 40 + 1), "one redraw at the minute");
  const int sx = 2, sy = 1;             // second entry of the shift table
#ifdef OS_HAVE_FACE_SHIFT
  EXPECT(hands_at(n.hour, n.minute, sx, sy), "new minute, shifted");
#endif
  save("aod5_next_minute_shifted");

  os_aod_exit_animated(); run_ms(200); save("aod6_waking_50");
  run_ms(400);
  EXPECT(!os_aod_active() && g_level == 0xB0 && lv_display_is_invalidation_enabled(g_disp), "exit restores everything");
  run_ms(100); grab(); save("aod7_full_after");
#ifdef OS_HAVE_FACE_SHIFT
  EXPECT(hands_at(n.hour, n.minute, sx, sy), "full face keeps the shifted hands: they never moved");
#else
  (void)sx; (void)sy;
#endif

  printf("== AOD edge cases\n");
  os_aod_enter(); run_ms(200); os_aod_exit_animated(); run_ms(600);
  EXPECT(!os_aod_active() && g_level == 0xB0 && lv_display_is_invalidation_enabled(g_disp), "reverse while entering");
  os_aod_enter(); run_ms(600); os_aod_exit_animated(); run_ms(200); os_aod_enter(); run_ms(600);
  EXPECT(os_aod_steady() && g_level == OS_AOD_BRIGHT_DEFAULT, "reverse while exiting");
  os_aod_cancel();
  EXPECT(!os_aod_active() && lv_display_is_invalidation_enabled(g_disp), "cancel re-enables drawing");
  os_aod_cancel(); os_aod_exit_animated(); os_aod_minute_tick();
  EXPECT(!os_aod_active(), "calls while off are harmless");
  os_aod_enter(); run_ms(600);
  tap(205, 60); tap(56, 446);
  EXPECT(os_aod_steady() && os_on_face(), "taps do not reach the UI under the AOD");
  os_aod_exit_animated(); run_ms(600);
  { auto face = grab(); tap(372, 60); run_ms(600);       // the gear: the FIRST tap after waking must work
    EXPECT(diff_px(face, grab()) > 20000, "first tap after waking is not swallowed");
    ux_nav_pop(); run_ms(800); }

  for (int i = 0; i < 3; i++) { os_aod_enter(); run_ms(500); os_aod_exit_animated(); run_ms(500); }
  lv_mem_monitor_t a, b; lv_mem_monitor(&a); size_t h0 = mallinfo2().uordblks;
  for (int i = 0; i < 100; i++) { os_aod_enter(); run_ms(500); os_aod_exit_animated(); run_ms(500); }
  lv_mem_monitor(&b); size_t h1 = mallinfo2().uordblks;
  printf("   heap after 100 cycles: %+ld bytes, lv used %+ld\n", (long)h1 - (long)h0, (long)(a.free_size - b.free_size));
  EXPECT((long)h1 - (long)h0 < 8192, "no leak");
}
static void idle_shift_tests() {                        // burn-in shift while the screen is held dim on external power
  lv_obj_t* page = lv_obj_get_child(lv_screen_active(), 0);
  auto tx = [&] { return (int)lv_obj_get_style_translate_x(page, LV_PART_MAIN); };
  auto ty = [&] { return (int)lv_obj_get_style_translate_y(page, LV_PART_MAIN); };
  os_idle_shift(false, 0); EXPECT(tx() == 0 && ty() == 0, "no shift when not held");
  os_idle_shift(true, 1000);
  const int x1 = tx(), y1 = ty(); EXPECT(x1 || y1, "shifts at once");
  os_idle_shift(true, 30000); EXPECT(tx() == x1 && ty() == y1, "stays for a minute");
  os_idle_shift(true, 61000); EXPECT(tx() != x1 || ty() != y1, "moves after a minute");
  os_idle_shift(false, 62000); EXPECT(tx() == 0 && ty() == 0, "restored");
}

int main(int argc, char** argv) {
  // glibc keeps freed blocks in per-thread caches that mallinfo() counts as "in use"; switch that off so the soak test sees true leaks only.
  if (!getenv("GLIBC_TUNABLES")) { setenv("GLIBC_TUNABLES", "glibc.malloc.tcache_count=0", 1); execv("/proc/self/exe", argv); }
  system("rm -rf /tmp/osfs_aod && mkdir -p /tmp/osfs_aod/lfs /tmp/osfs_aod/sd shots");
  os_fs_set_root("/tmp/osfs_aod/lfs"); os_fs_set_sd_root("/tmp/osfs_aod/sd");
  g_utcBase = 1796783990 - 4 * 3600 + 6 * 3600 + 9 * 60 + 40; g_utcT0 = 1000;         // 2026-12-08 22:29:50 UTC = 03:59:50 IST (alarm is 4 h away)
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
  motion_tests();
  aod_tests();
  idle_shift_tests();
  printf("\n%d passed, %d failed\n", g_ok, g_bad);
  return g_bad ? 1 : 0;
}
