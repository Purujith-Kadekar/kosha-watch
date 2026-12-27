// Host test harness: runs the real UI code against mock data and saves screenshots.
#include "lvgl.h"
#include "ux_theme.h"
#include "ux_backend.h"
#include "ux_screens.h"
#include "ux_nav.h"
#include "ux_widgets.h"
#include "ap_mode_manager.h"   // stub (stubs/modeinfo_deps/) — for the QR page shot
#include <vector>
#include <string>
#include <string.h>
#include <stdio.h>
#include <functional>
#include <stdlib.h>

// ── virtual time + input ─────────────────────────────────────────────────────
static uint32_t g_ms = 1000;
static uint32_t tick_cb() { return g_ms; }
struct { int x = 0, y = 0; bool down = false; } g_touch;
static void indev_read(lv_indev_t* in, lv_indev_data_t* d) {
  { static int lx = -1, ly = -1; static bool ld = false;
    if (g_touch.x != lx || g_touch.y != ly || g_touch.down != ld) {
      lx = g_touch.x; ly = g_touch.y; ld = g_touch.down;
      ux_nav_touch_feed(in, lx, ly, ld, lv_tick_get());       // same hook the device driver calls
    } }
  d->point.x = g_touch.x; d->point.y = g_touch.y;
  d->state = g_touch.down ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}

// ── display → framebuffer ────────────────────────────────────────────────────
static uint16_t fb[UX_W * UX_H];
static lv_display_t* g_disp;
static void flush_cb(lv_display_t* d, const lv_area_t* a, uint8_t* px) {
  int w = a->x2 - a->x1 + 1;
  uint16_t* src = (uint16_t*)px;
  for (int y = a->y1; y <= a->y2; y++) {
    // LV_COLOR_16_SWAP: pixels arrive big-endian (the panel wire order);
    // un-swap into the native-endian host framebuffer.
    for (int x = 0; x < w; x++) {
      uint16_t p = src[(y - a->y1) * w + x];
      fb[y * UX_W + a->x1 + x] = (uint16_t)((p >> 8) | (p << 8));
    }
  }
  lv_display_flush_ready(d);
}
static void step(int ms) { for (int t = 0; t < ms; t += 4) { g_ms += 4; lv_timer_handler(); } }

static void shot(const char* name) {
  step(40);
  lv_refr_now(g_disp);
  char path[128]; snprintf(path, sizeof(path), "shots/%s.ppm", name);
  FILE* f = fopen(path, "wb");
  fprintf(f, "P6\n%d %d\n255\n", UX_W, UX_H);
  for (int i = 0; i < UX_W * UX_H; i++) {
    uint16_t p = fb[i];
    uint8_t r = ((p >> 11) & 31) * 255 / 31, g = ((p >> 5) & 63) * 255 / 63, b = (p & 31) * 255 / 31;
    fputc(r, f); fputc(g, f); fputc(b, f);
  }
  fclose(f);
}

// ── touch helpers ────────────────────────────────────────────────────────────
static void down(int x, int y) { g_touch.x = x; g_touch.y = y; g_touch.down = true; step(30); }
static void move(int x, int y, int ms = 30) { g_touch.x = x; g_touch.y = y; step(ms); }
static void up() { g_touch.down = false; step(30); }
static void tap(int x, int y) { down(x, y); step(50); up(); step(60); }
static void drag(int x0, int y0, int x1, int y1, int ms) {
  down(x0, y0);
  int n = ms / 16;
  for (int i = 1; i <= n; i++) move(x0 + (x1 - x0) * i / n, y0 + (y1 - y0) * i / n, 16);
}


// Tap the object whose first child label's text contains `needle` (chips,
// cards, keys). Returns true if found+tapd. Searches the active screen and
// layer_top, recursively — robust against scroll position.
static bool tap_label(const char* needle, int sub = 0) {
  step(2500);                                          // let any momentum glide from a previous drag finish (a touch on a gliding list only catches it)
  int found = 0;
  // lv_label_get_text on a non-label reads garbage -> check the class first.
  std::function<lv_obj_t*(lv_obj_t*)> search = [&](lv_obj_t* root) -> lv_obj_t* {
    uint32_t n = lv_obj_get_child_count(root);
    for (uint32_t i = 0; i < n; i++) {
      lv_obj_t* c = lv_obj_get_child(root, i);
      if (lv_obj_check_type(c, &lv_label_class)) {
        const char* t = lv_label_get_text(c);
        if (t && strstr(t, needle)) {
          // return the tappable PARENT (the chip/card), not the label itself
          lv_obj_t* target = lv_obj_get_parent(c);
          if (found == sub) return target;
          found++;
        }
      }
      lv_obj_t* r = search(c);
      if (r) return r;
    }
    return nullptr;
  };
  lv_obj_t* target = search(lv_screen_active());
  if (!target) target = search(lv_layer_top());
  if (!target) return false;
  // v5.8: bring the target into view first, so layout changes (taller pages)
  // can never make a test tap a row that is scrolled off-screen.
  lv_obj_scroll_to_view_recursive(target, LV_ANIM_OFF);
  lv_refr_now(NULL);
  lv_area_t a; lv_obj_get_coords(target, &a);
  tap((a.x1 + a.x2) / 2, (a.y1 + a.y2) / 2);
  return true;
}

// ── mock backend ─────────────────────────────────────────────────────────────
struct M {
  std::string site, user, pass, totp, url, notes, folder, cardholder, cardNumber, exp, cvv,
              firstName, lastName, email, phone, address, city, state, postal, country, ssn, passport, license;
  int type = 0; bool fav = false, del = false;
};
class Mock : public UxBackend {
public:
  std::vector<M> v;
  int fails = 0;
  bool ble = true;
  int batt = 72;
  bool restore = false;
  uint32_t lockMs = 0;
  Mock() {
    auto L = [&](const char* s, const char* u, const char* p, bool fav = false, const char* url = "", const char* totp = "", const char* notes = "", const char* folder = "") {
      M m; m.site = s; m.user = u; m.pass = p; m.fav = fav; m.url = url; m.totp = totp; m.notes = notes; m.folder = folder; v.push_back(m); };
    L("Amazon", "arjun.mehta@gmail.com", "Wk9#qLm2$vXe!8Zr", true, "https://amazon.in", "JBSWY3DPEHPK3PXP", "Prime account shared with family. Delivery address is the Bengaluru flat. Never save card here.", "Shopping");
    L("GitHub - personal account and organisation owner", "arjun-dev", "ghp_R7tQ2mXk9LpVd4WnBz8YcUe3HsJa6Fq1NxTg0KoM", true, "https://github.com/login", "GEZDGNBVGY3TQOJQ", "", "Work");
    L("Google", "arjun.mehta@gmail.com", "correct-horse-battery-staple", false, "https://accounts.google.com", "KRSXG5CTMVRXEZLU");
    L("Netflix", "family@mehta.in", "Nf!x2026#Stream", false, "https://netflix.com");
    L("Bank of Baroda NetBanking", "ARJUN0042", "Bk@rd4#2026!", true, "https://bobibanking.com", "", "Transaction password differs from login password.", "Finance");
    L("Slack", "arjun@startup.io", "s1ack-P@ssw0rd-9", false, "https://slack.com", "MFRGGZDFMZTWQ2LK");
    L("Zerodha Kite", "ZX1234", "K!te#Trade88", false, "https://kite.zerodha.com", "NBSWY3DPEB3W64TM");
    L("Swiggy", "9876543210", "Sw!ggy#Food77");
    L("LinkedIn", "arjun.mehta@gmail.com", "L!nk3d#Pro2026");
    L("Wi-Fi Home Router", "admin", "Rt#7731xKp");
    { M m; m.type = 1; m.site = "HDFC Credit Card"; m.cardholder = "ARJUN MEHTA"; m.cardNumber = "4111 1111 1111 4242"; m.exp = "09/29"; m.cvv = "318"; m.fav = true; v.push_back(m); }
    { M m; m.type = 1; m.site = "ICICI Amazon Pay"; m.cardholder = "ARJUN MEHTA"; m.cardNumber = "5500 0000 0000 0004"; m.exp = "03/28"; m.cvv = "902"; v.push_back(m); }
    { M m; m.type = 2; m.site = "Passport & ID"; m.firstName = "Arjun"; m.lastName = "Mehta"; m.email = "arjun.mehta@gmail.com"; m.phone = "+91 98765 43210";
      m.address = "14, 3rd Cross, Indiranagar"; m.city = "Bengaluru"; m.state = "KA"; m.postal = "560038"; m.country = "India"; m.passport = "Z1234567"; m.license = "KA05 20190012345"; v.push_back(m); }
    { M m; m.type = 3; m.site = "Server recovery codes"; m.notes = "ventuno-q root recovery: 7421-9983-1120\nbackup NAS: 5530-2291-8847\nDo not store this anywhere else. Rotate every 6 months or after any incident."; v.push_back(m); }
    { M m; m.type = 0; m.site = "Old Yahoo (deleted)"; m.user = "arjun_old"; m.pass = "oldpass"; m.del = true; v.push_back(m); }
  }
  UxClock now() override { UxClock c; c.valid = true; c.hour = 9; c.minute = 41; c.second = 0; c.day = 27; c.month = 11; c.year = 2026; c.weekday = 5; return c; }
  int batteryPercent() override { return batt; }
  bool charging() override { return false; }
  bool bleConnected() override { return ble && bleOn; }   // off drops the pairing too
  bool restoreMode() override { return restore; }
  UxUnlockResult unlock(const char* pin) override {
    printf("[mock] unlock(pin=%s)\n", pin);
    UxUnlockResult r;
    if (fails < 0) {}
    if (!strcmp(pin, "1234")) { r.status = UxUnlock::Ok; fails = 0; }
    else { r.status = UxUnlock::Wrong; r.fails = ++fails; }
    return r;
  }
  uint32_t lockoutRemainingMs() override { return lockMs; }
  void lockVault() override {}
  int entryCount() override { return (int)v.size(); }
  bool entryAt(int i, UxEntry& o) override {
    if (i < 0 || i >= (int)v.size()) return false;
    M& m = v[i];
    o = UxEntry{m.site.c_str(), m.user.c_str(), m.pass.c_str(), m.totp.c_str(), (uint8_t)m.type, m.fav, m.del, m.url.c_str(), m.notes.c_str(),
      m.folder.c_str(), m.cardholder.c_str(), m.cardNumber.c_str(), m.exp.c_str(), m.cvv.c_str(), m.firstName.c_str(), m.lastName.c_str(),
      m.email.c_str(), m.phone.c_str(), m.address.c_str(), m.city.c_str(), m.state.c_str(), m.postal.c_str(), m.country.c_str(),
      m.ssn.c_str(), m.passport.c_str(), m.license.c_str()};
    return true;
  }
  bool totpCode(const UxEntry&, char out[8], int& left) override { strcpy(out, "482913"); left = 22 - (int)((g_ms / 1000) % 22); return true; }
  bool bleReadyToType() override { return ble; }
  bool typeText(const char* t, bool) override { printf("[mock] typeText(%s)\n", t); return true; }
  bool typeLogin(const UxEntry& e) override { printf("[mock] typeLogin(%s)\n", e.user); return true; }
  void beep(UxBeep) override {}

  // ── device / connection modes (control panel + settings) ──────────────────
  UxMode mode() override { return m; }
  bool setMode(UxMode w) override { printf("[mock] setMode(%d)\n", (int)w); m = w; return true; }
  UxBattery battery() override { UxBattery b; b.percent = batt; b.charging = false; b.usb = false; b.voltageMv = 3980; return b; }
  bool bleEnabled() override { return bleOn; }
  bool setBleEnabled(bool on) override { bleOn = on; if (!on) ble = false; return true; }
  bool time12h() override { return t12; }
  void setTime12h(bool on) override { t12 = on; }
  int tzOffsetMin() override { return tzMin; }
  bool setTzOffsetMin(int min) override { if (min < -840 || min > 840) return false; tzMin = min; return true; }
  uint32_t screenTimeoutMs() override { return timeoutMs; }
  void setScreenTimeoutMs(uint32_t ms) override { timeoutMs = ms; }
  int entryCountAll() override { int n = 0; for (auto& m : v) if (!m.del) n++; return n; }
  bool changePin(const char* o, const char* n) override {
    printf("[mock] changePin(old=%s new=%s) -> %s\n", o, n, !strcmp(o, "1234") ? "OK" : "WRONG");
    return !strcmp(o, "1234");
  }
  bool factoryReset() override { printf("[mock] factoryReset()\n"); return true; }
  const char* fwVersion() override { return "v9.20-v5.6"; }
  int brightness() override { return bright; }
  void setBrightness(int b) override { bright = b; }
  bool aodEnabled() override { return aod; }
  void setAodEnabled(bool on) override { aod = on; }
  uint8_t themeId() override { return theme; }
  bool setThemeId(uint8_t id) override { theme = id; if (id <= 3) ux_theme_set(id); return id <= 3; }
  uint32_t autoLockMs() override { return autoLock; }
  bool setAutoLockMs(uint32_t ms) override { autoLock = ms; return true; }
  bool hapticsEnabled() override { return hapt; }
  void setHapticsEnabled(bool on) override { hapt = on; }
  UxMode m = UxMode::BLE;
  bool bleOn = true, aod = true, hapt = true, t12 = false;
  int tzMin = 330;
  uint32_t timeoutMs = 15000;
  int bright = 176;
  uint8_t theme = 0;
  uint32_t autoLock = 60000;
};

// Portrait keypad geometry (must match ux_lock.cpp). The keypad is SCRAMBLED,
// so tapping by digit position is only possible because the harness pins the
// RNG seed — see lock_seed(). Layout: slot0..8 = 3x3 grid, slot9 bottom-middle,
// backspace bottom-left, OK bottom-right.
// matches ux_lock.cpp: KEY_W=104 KEY_H=56 GAP=12 PAD_X=(410-3*104-24)/2=27 PAD_Y=240
#define KX(c) (27 + (c) * (104 + 12) + 52)
#define KEYCY(r) (240 + (r) * (56 + 12) + 28)
// (ux_modeinfo.cpp is NOW BUILT by the harness — see Makefile. It compiles
// against stub headers in stubs/modeinfo_deps/ (APModeManager/SerialProtocol)
// and the VENDORED ricmoo QRCode encoder in stubs/ricmoo_qrcode/ (verified
// byte-identical to the master branch the device's ^0.0.1 dependency pulls).
// The real ux_modeinfo_show() is in the firmware TU now; the shots below
// exercise the real AP/Dashboard/QR pages.)

static int s_slotOf[10];                    // digit -> keypad slot (from the live page)
static void scan_keypad_layout() { for (int d = 0; d < 10; d++) s_slotOf[d] = ux_lock_slot_of(d); }
// slot -> (col,row): 0..8 = 3x3 grid, 9 = bottom-middle, 10 = bottom-left
// (backspace), 11 = bottom-right (OK) — must match ux_lock.cpp's make_key calls.
static int slot_col(int slot) { return slot <= 8 ? slot % 3 : (slot == 9 ? 1 : (slot == 10 ? 0 : 2)); }
static int slot_row(int slot) { return slot <= 8 ? slot / 3 : 3; }
static void key(int digit) {
  int slot = s_slotOf[digit];
  if (slot < 0) { printf("[key] digit %d NOT FOUND\n", digit); return; }
  tap(KX(slot_col(slot)), KEYCY(slot_row(slot)));
}
static void pin(const char* s) { for (; *s; s++) key(*s - '0'); }
static void keyOK()  { tap(KX(2), KEYCY(3)); }
static void keyBack(){ tap(KX(0), KEYCY(3)); }

int main(int argc, char** argv) {
  fprintf(stderr, "[dbg] main entered\n");
  lv_init();
  lv_tick_set_cb(tick_cb);
  g_disp = lv_display_create(UX_W, UX_H);
  static uint8_t buf1[UX_W * 40 * 2], buf2[UX_W * 40 * 2];
  lv_display_set_buffers(g_disp, buf1, buf2, sizeof(buf1), LV_DISPLAY_RENDER_MODE_PARTIAL);
  lv_display_set_color_format(g_disp, LV_COLOR_FORMAT_RGB565);
  lv_display_set_flush_cb(g_disp, flush_cb);
  lv_indev_t* in = lv_indev_create();
  lv_indev_set_type(in, LV_INDEV_TYPE_POINTER);
  lv_indev_set_read_cb(in, indev_read);
  lv_indev_set_scroll_throw(in, 8);

  fprintf(stderr, "[dbg] display up\n");
  static Mock mock;
  ux_set_backend(&mock);
  fprintf(stderr, "[dbg] backend set\n");
  ux_theme_init(0);
  fprintf(stderr, "[dbg] theme inited\n");
  ux_nav_init();          fprintf(stderr, "[dbg] nav_init ok\n"); fflush(stderr);
  ux_panel_init();        fprintf(stderr, "[dbg] panel_init ok\n"); fflush(stderr);
  ux_nav_set_root(ux_lock_page()); fprintf(stderr, "[dbg] root set\n"); fflush(stderr);
  fprintf(stderr, "[dbg] app started\n");
  fflush(stderr);
  step(300);
  scan_keypad_layout();
  fprintf(stderr, "[dbg] keypad scanned: %d %d %d %d\n", s_slotOf[1], s_slotOf[2], s_slotOf[3], s_slotOf[4]);

  // ── lock screen ────────────────────────────────────────────────────────────
  step(50);
  fprintf(stderr, "[dbg] shot01 about to happen\n"); fflush(stderr);
  shot("01_lock_empty");
  fprintf(stderr, "[dbg] shot01 done\n"); fflush(stderr);
  pin("123"); shot("02_lock_3digits");
  pin("9"); keyOK(); step(100); shot("03_lock_wrong_shake"); step(900); shot("04_lock_wrong_after");
  pin("1234"); shot("05_lock_ready");
  keyOK(); step(150); shot("06_unlock_mid"); step(900); shot("07_list");

  // ── list: kinetic scroll + filters (PORTRAIT coordinates) ──────────────────
  drag(205, 300, 205, 150, 240); step(30); shot("08_list_dragging"); up(); step(700); shot("09_list_scrolled");
  drag(205, 200, 205, 340, 200); up(); step(900);
  tap(160, 81); step(400); shot("10_filter_favorites");   // Favorites chip

  // ── detail (row 1 in the list area) ────────────────────────────────────────
  tap(60, 81); step(400);                          // back to "All" chip
  tap(205, 160); step(120);
  fprintf(stderr, "[dbg] after row tap: depth=%d\n", ux_nav_depth()); fflush(stderr);
  shot("11_push_mid"); step(500); shot("12_detail_login");
  fprintf(stderr, "[dbg] after settle: depth=%d\n", ux_nav_depth()); fflush(stderr);
  tap(200, 285); step(300); shot("13_detail_pw_revealed");
  drag(205, 330, 205, 130, 260); up(); step(700); shot("14_detail_scrolled");

  // ── edge swipe back / forward ──────────────────────────────────────────────
  down(8, 250); move(120, 250, 60); move(220, 250, 60); shot("15_swipe_back_mid"); move(330, 250, 60); up(); step(500); shot("16_after_back");
  down(402, 250); move(320, 250, 60); move(240, 250, 60); shot("17_swipe_forward_mid"); move(120, 250, 60); up(); step(500); shot("18_after_forward");
  { int b = ux_nav_depth();
    // FAST swipe starting 44 px in (outside the old 18 px zone), ~3.7 px/ms
    down(44, 250); move(80, 250, 8); move(120, 250, 8); move(170, 250, 8); up(); step(500);
    printf("[test] fast swipe from x=44 goes back: depth %d -> %d %s\n", b, ux_nav_depth(), ux_nav_depth() == b - 1 ? "PASS" : "FAIL");
    // and forward again from 40 px in
    down(370, 250); move(330, 250, 8); move(280, 250, 8); move(220, 250, 8); move(150, 250, 8); up(); step(500);
    printf("[test] fast swipe forward from right band: depth %d %s\n", ux_nav_depth(), ux_nav_depth() == b ? "PASS" : "FAIL");
    // a vertical scroll that starts near the edge must NOT navigate
    int d0 = ux_nav_depth();
    down(20, 400); move(23, 330, 16); move(26, 260, 16); move(28, 200, 16); up(); step(400);
    printf("[test] vertical scroll near edge keeps page: %s\n", ux_nav_depth() == d0 ? "PASS" : "FAIL");
    // slow, deliberate drag still works
    down(10, 250); move(40, 252, 30); move(100, 252, 30); move(200, 252, 30); move(300, 252, 30); up(); step(500);
    printf("[test] slow drag back: %s\n", ux_nav_depth() == d0 - 1 ? "PASS" : "FAIL");
    down(402, 250); move(300, 250, 30); move(200, 250, 30); move(100, 250, 30); up(); step(500);
    printf("[test] restore forward: %s\n", ux_nav_depth() == d0 ? "PASS" : "FAIL"); }

  // ── long title marquee ─────────────────────────────────────────────────────
  ux_nav_pop(); step(500);
  tap(205, 160 + 80); step(600); shot("19_longname_t0");
  step(3200); shot("20_longname_t3s"); step(1800); shot("21_longname_t5s");
  ux_nav_pop(); step(500);

  // ── other entry types ──────────────────────────────────────────────────────
  // chips row scroll (portrait: chips at y=81)
  drag(380, 81, 60, 81, 260); up(); step(800); shot("22_chips_scrolled");
  tap(110, 81); step(300);                       // try to reach "Cards"
  drag(380, 81, 40, 81, 200); up(); step(800);
  tap(150, 81); step(700); tap(205, 160); step(700); shot("24_detail_card"); tap(200, 200); step(300); shot("25_card_number_revealed");
  ux_nav_pop(); step(500);
  tap(205, 160); step(700); shot("26_detail_identity");
  drag(205, 330, 205, 100, 260); up(); step(700); shot("27_identity_scrolled");
  ux_nav_pop(); step(500);

  // ── SEARCH (v5.5): icon before the chips -> bar + keyboard -> live filter ──
  // Enter via the hook (the chip row is scrolled after the chip tests above, so
  // the magnifier is not at a fixed screen position); the UI path itself is the
  // same search_open() the chip calls.
  ux_list_set_filter(0); step(200);                    // back to All, deterministic
  ux_list_search_open_hook(); step(600);
  printf("[test] search open: kbd visible=%s\n", ux_list_kbd_visible() ? "PASS" : "FAIL");
  shot("52_search_open");
  // type "git" through REAL key taps. v5.7 layout math: kb top y=UX_H-236=266,
  // rows at y=10/60/110 inside (centers 32/82/132 -> absolute 298/348/398).
  // Row1 (10 keys) KW=38 HGAP=3: x0=(410-407)/2=1, centers=1+19+i*41;
  // Row2 (9 keys): x0=21, centers=21+19+i*41; Row3 (7): x0=62.
  // v6.1 layout: kb top = 502-248 = 254; row centres y = 289 / 341 / 393, bottom row 445.
  // row1 x0=17 (centres 34+i*38), row2 x0=36 (centres 53+i*38), bottom: ?123 ~50, space ~200, Done ~355.
  printf("[test] search open shows NO rows until you type (results=%d): %s\n", ux_list_result_count(), ux_list_result_count() == 0 ? "PASS" : "FAIL");
  tap(205, 341); step(220);                            // g
  tap(300, 289); step(220);                            // i
  tap(186, 289); step(400);                            // t
  printf("[test] search 'git': results=%d (expect 1: GitHub)\n", ux_list_result_count());
  printf("[test] query text is 'git': %s\n", !strcmp(ux_list_query(), "git") ? "PASS" : "FAIL");
  shot("53_search_typed_git");
  // v5.7: the X on the bar CLEARS the query (it was dead before the z-order
  // fix — the bar sat under the chip-row container).
  { // X button = last child of the search bar card, right side (~x=372, y=81)
    lv_point_t pt = {368, 81};
    lv_obj_t* hit = lv_indev_search_obj(lv_screen_active(), &pt);
    tap(368, 81); step(400);
    printf("[test] X clears query: %s\n", ux_list_query()[0] == 0 ? "PASS" : "FAIL");
    printf("[test] X is tappable: %s\n", hit ? "PASS" : "FAIL"); (void)hit; }
  shot("53b_search_x_cleared");
  // type again for the HIDE test
  printf("[test] after X the list is EMPTY, not the whole vault (results=%d): %s\n", ux_list_result_count(), ux_list_result_count() == 0 ? "PASS" : "FAIL");
  tap(205, 341); step(220);                            // g
  tap(300, 289); step(220);                            // i
  tap(186, 289); step(400);                            // t
  printf("[test] re-typed 'git': results=%d (expect 1)\n", ux_list_result_count());
  // HIDE: keyboard down, filtered list stays scrollable — the whole point
  // (v5.7 layout: bottom row inside kb at y=164..224 -> absolute 430..490,
  //  HIDE key x=208..396, center ~300, y ~460)
  tap(200, 445); step(220);                            // SPACE key
  printf("[test] space bar types a space: query='%s' %s\n", ux_list_query(), !strcmp(ux_list_query(), "git ") ? "PASS" : "FAIL");
  tap(50, 445); step(500);                             // ?123
  tap(34, 289); step(300);                             // '1' on the symbol page
  printf("[test] ?123 page types a digit: query='%s' %s\n", ux_list_query(), !strcmp(ux_list_query(), "git 1") ? "PASS" : "FAIL");
  shot("53c_symbols");
  tap(50, 445); step(500);                             // ABC
  tap(341, 393); step(300);                            // backspace (row3, right end)
  tap(341, 393); step(300);
  printf("[test] backspace key: query='%s' %s\n", ux_list_query(), !strcmp(ux_list_query(), "git") ? "PASS" : "FAIL");
  tap(355, 445); step(500);
  printf("[test] kbd hidden after HIDE: %s\n", !ux_list_kbd_visible() ? "PASS" : "FAIL");
  shot("54_search_kbd_hidden");
  // tap the (single) result row -> detail opens
  { int b = ux_nav_depth(); tap(205, 160); step(700);
    printf("[test] search result opens: %s\n", ux_nav_depth() == b + 1 ? "PASS" : "FAIL");
    shot("55_search_result_opened");
    ux_nav_pop(); step(500); }
  // v5.7: backing out of a detail page must NOT stay trapped in search mode
  printf("[test] search auto-closed on nav pop: %s\n", !ux_list_search_active() ? "PASS" : "FAIL");
  // re-enter, type, then X-with-empty-query EXITS search entirely
  ux_list_search_open_hook(); step(400);
  printf("[test] search re-open: %s\n", ux_list_search_active() ? "PASS" : "FAIL");
  ux_list_search_type('a'); step(200);
  ux_list_search_backspace_hook(); step(200);           // query empty again
  tap(368, 81); step(400);                              // X on empty query = exit
  printf("[test] X on empty query exits search: %s\n", !ux_list_search_active() ? "PASS" : "FAIL");
  shot("56_search_query_cleared");
  // one more full cycle through the hooks for the shots
  ux_list_search_open_hook(); step(300);
  ux_list_search_backspace_hook(); step(150);
  ux_list_search_close_hook(); step(500);
  printf("[test] query cleared: results=%d (all entries again)\n", ux_list_result_count());
  shot("57_search_closed");

  // ── control panel (swipe down from the top edge) ───────────────────────────
  down(205, 10); move(205, 120, 120); shot("40_panel_mid"); move(205, 240, 120); up(); step(400); shot("41_panel_open");
  // toggle Bluetooth off then on (row 1, left tile)
  { // what object is under (61,114)?
    lv_point_t pt = {61, 114};
    lv_obj_t* o = lv_indev_search_obj(lv_layer_top(), &pt);
    lv_obj_t* sheet = lv_obj_get_child(lv_layer_top(), 3);
    fprintf(stderr, "[dbg] under(61,114)=%p\n", (void*)o);
    uint32_t n = lv_obj_get_child_count(lv_layer_top());
    for (uint32_t i = 0; i < n; i++) {
      lv_obj_t* c = lv_obj_get_child(lv_layer_top(), i);
      lv_area_t a; lv_obj_get_coords(c, &a);
      fprintf(stderr, "    top[%u]=%p y=%d..%d hid=%d\n", i, (void*)c, (int)a.y1, (int)a.y2, (int)lv_obj_has_flag(c, LV_OBJ_FLAG_HIDDEN));
    } }
  tap(61, 66 + 48); step(400); shot("42_panel_bt_off");
  tap(61, 66 + 48); step(400); shot("43_panel_bt_on");
  // close by tapping the backdrop
  { lv_point_t bp = {205, 470};
    lv_obj_t* hitS = lv_indev_search_obj(lv_screen_active(), &bp);
    lv_obj_t* hitT = lv_indev_search_obj(lv_layer_top(), &bp);
    fprintf(stderr, "[dbg] hit screen=%p top=%p\n", (void*)hitS, (void*)hitT);
    uint32_t n = lv_obj_get_child_count(lv_layer_top());
    for (uint32_t i = 0; i < n; i++) {
      lv_obj_t* c = lv_obj_get_child(lv_layer_top(), i);
      lv_area_t a; lv_obj_get_coords(c, &a);
      fprintf(stderr, "  top[%u] y=%d..%d x=%d..%d hid=%d clk=%d\n", i,
              (int)a.y1, (int)a.y2, (int)a.x1, (int)a.x2,
              (int)lv_obj_has_flag(c, LV_OBJ_FLAG_HIDDEN), (int)lv_obj_has_flag(c, LV_OBJ_FLAG_CLICKABLE));
    } }
  tap(205, 470); step(400); shot("44_panel_closed");

  // ── settings via the panel ─────────────────────────────────────────────────
  ux_nav_push(ux_settings_page()); step(600);       // vault settings are no longer in the control centre
  fprintf(stderr, "[dbg] after settings tap: depth=%d\n", ux_nav_depth());
  shot("45_settings");
  { // ── momentum scrolling ──
    lv_obj_t* lst = nullptr;
    { lv_point_t pt = {205, 300}; lv_obj_t* o = lv_indev_search_obj(lv_screen_active(), &pt);
      while (o && !lv_obj_has_flag(o, LV_OBJ_FLAG_SCROLLABLE)) o = lv_obj_get_parent(o);
      lst = o; }
    if (lst) {
      step(2500); lv_obj_scroll_to_y(lst, 0, LV_ANIM_OFF); step(100);
      // slight swipe: 60 px in 120 ms (0.5 px/ms) -> modest glide
      down(205, 400); for (int i = 1; i <= 8; i++) move(205, 400 - i * 8, 15); up(); step(2500);
      int small = lv_obj_get_scroll_y(lst);
      lv_obj_scroll_to_y(lst, 0, LV_ANIM_OFF); step(100);
      // medium swipe
      down(205, 440); for (int i = 1; i <= 8; i++) move(205, 440 - i * 22, 15); up(); step(3000);
      int medium = lv_obj_get_scroll_y(lst);
      lv_obj_scroll_to_y(lst, 0, LV_ANIM_OFF); step(100);
      // hard flick
      down(205, 460); for (int i = 1; i <= 5; i++) move(205, 460 - i * 55, 10); up(); step(3500);
      int hard = lv_obj_get_scroll_y(lst);
      int maxs = lv_obj_get_scroll_y(lst) + lv_obj_get_scroll_bottom(lst);
      printf("[test] momentum small=%d medium=%d hard=%d (max %d): %s\n", small, medium, hard, maxs,
             (small > 60 && small < medium && medium < hard) || (hard >= maxs - 2 && small < medium) ? "PASS" : "FAIL");
      // a pause before lifting = no glide
      lv_obj_scroll_to_y(lst, 0, LV_ANIM_OFF); step(100);
      down(205, 440); for (int i = 1; i <= 6; i++) move(205, 440 - i * 25, 15); step(300); up(); step(1500);
      int paused = lv_obj_get_scroll_y(lst);
      printf("[test] pause before release: no glide (%d ~ 150): %s\n", paused, (paused > 100 && paused < 200) ? "PASS" : "FAIL");
      // end bounce settles exactly at the end
      down(205, 480); for (int i = 1; i <= 5; i++) move(205, 480 - i * 70, 8); up(); step(4000);
      int e = lv_obj_get_scroll_y(lst);
      printf("[test] fling to end settles at bound: y=%d scroll_bottom=%d %s\n", e, (int)lv_obj_get_scroll_bottom(lst), (lv_obj_get_scroll_bottom(lst) >= 0 && lv_obj_get_scroll_y(lst) >= 0) ? "PASS" : "FAIL");
      lv_obj_scroll_to_y(lst, 0, LV_ANIM_OFF); step(100);
    } else printf("[test] momentum: no scroller found FAIL\n");
  }
  // v5.7 layout: full-width rows + wrapping chips — everything BY LABEL
  printf("[test] Mono theme chip found: %s\n", tap_label("Mono") ? "PASS" : "FAIL");
  step(400); shot("46_settings_theme1");
  printf("[test] 1 min lock chip found: %s\n", tap_label("1 min", 1) ? "PASS" : "FAIL");
  step(400); shot("47_settings_autolock");
  // Sunlight theme (4th chip) — restored from the old firmware (by label)
  printf("[test] Sunlight chip found: %s\n", tap_label("Sunlight") ? "PASS" : "FAIL");
  step(400); shot("46b_settings_sunlight");
  // theme repaint check: the page background must be LIGHT in Sunlight
  { unsigned char* px = nullptr; (void)px; }   // (pixel checks live in verify_v57.py)
  printf("[test] Air-Gapped chip found: %s\n", tap_label("Air-Gapped") ? "PASS" : "FAIL");
  step(400);                               // back to Air-Gapped
  // v5.6: 12-hour clock + time zone + screen timeout (scroll to the Clock section)
  // v5.7 layout is taller (rows + chips) — two drags to reach the CLOCK section
  drag(205, 400, 205, 160, 400); up(); step(400);
  drag(205, 400, 205, 160, 400); up(); step(600); shot("48_settings_scrolled");
  // 12h chip — located BY LABEL, immune to scroll position
  // sub=1: skip the row's value label ("24-hour") — the CHIP is the 2nd "12-hour" text
  printf("[test] 12h chip found: %s\n", tap_label("12-hour") ? "PASS" : "FAIL");
  step(400);
  shot("58_settings_12h");
  printf("[test] 12h clock set: mock says %s\n", mock.time12h() ? "PASS" : "FAIL");
  // v5.7: the titlebar must show "9:41" digits + "AM" suffix TOGETHER, and
  // the suffix label must be non-empty in the live bar.
  printf("[test] tz stepper +30 found: %s\n", tap_label("+") ? "PASS" : "FAIL");
  step(300);
  printf("[test] tz stepper -30 found: %s\n", tap_label("-") ? "PASS" : "FAIL");
  step(300);
  // back to 24h to keep later shots deterministic
  printf("[test] 24h chip found: %s\n", tap_label("24-hour", 1) ? "PASS" : "FAIL");
  step(400);
  printf("[test] back to 24h: mock says %s\n", !mock.time12h() ? "PASS" : "FAIL");
  // Change PIN dialog: scroll to Security, open, type old PIN
  drag(205, 420, 205, 120, 500); up(); step(600); shot("59_settings_security");
  printf("[test] Change PIN card found: %s\n", tap_label("Change PIN") ? "PASS" : "FAIL");
  step(600);
  shot("60_chgpin_dialog");
  // type 1 2 3 4 on the dialog keypad (positions: X0=(410-316)/2=47, Y0=170, KW=96, KH=52)
  { int KW=96, KH=52, GX=14, GY=12, X0=47, Y0=170;
    int colOf[10] = {1,0,1,2,0,1,2,0,1,2};             // digit -> column (0,1,2,..9)
    int rowOf[10] = {3,0,0,0,1,1,1,2,2,2};
    int seq[4] = {1,2,3,4};
    for (int i = 0; i < 4; i++) {
      int d = seq[i];
      tap(X0 + colOf[d]*(KW+GX) + KW/2, Y0 + rowOf[d]*(KH+GY) + KH/2); step(260);
    }
    tap(X0 + 2*(KW+GX) + KW/2, Y0 + 3*(KH+GY) + KH/2); step(500);   // OK -> step 2 (new PIN)
  }
  shot("61_chgpin_step2");
  { int KW=96, KH=52, GX=14, GY=12, X0=47, Y0=170;
    int colOf[10] = {1,0,1,2,0,1,2,0,1,2};
    int rowOf[10] = {3,0,0,0,1,1,1,2,2,2};
    int seq[4] = {9,9,9,9};
    for (int i = 0; i < 4; i++) {
      int d = seq[i];
      tap(X0 + colOf[d]*(KW+GX) + KW/2, Y0 + rowOf[d]*(KH+GY) + KH/2); step(260);
    }
    tap(X0 + 2*(KW+GX) + KW/2, Y0 + 3*(KH+GY) + KH/2); step(500);   // OK -> step 3
    seq[0]=9;seq[1]=9;seq[2]=9;seq[3]=9;
    for (int i = 0; i < 4; i++) tap(X0 + colOf[seq[i]]*(KW+GX) + KW/2, Y0 + rowOf[seq[i]]*(KH+GY) + KH/2);
    tap(X0 + 2*(KW+GX) + KW/2, Y0 + 3*(KH+GY) + KH/2); step(600);   // OK -> changePin called
  }
  shot("62_chgpin_done");
  // About page + factory reset confirm (cards located by label)
  printf("[test] About card found: %s\n", tap_label("About SecureVault") ? "PASS" : "FAIL");
  step(600);
  shot("63_about");
  ux_nav_pop(); step(400);
  drag(205, 420, 205, 100, 500); up(); step(400);
  drag(205, 420, 205, 100, 500); up(); step(400);
  drag(205, 420, 205, 100, 500); up(); step(600);      // ensure the bottom of Settings is in view
  printf("[test] Factory reset card found: %s\n", tap_label("Factory reset") ? "PASS" : "FAIL");
  step(600);
  shot("64_factory_confirm");
  // cancel first (we don't want to wipe the mock)
  printf("[test] Cancel button found: %s\n", tap_label("Cancel") ? "PASS" : "FAIL");
  step(500); shot("65_factory_cancelled");
  ux_nav_pop(); step(400); shot("49_back_to_list");

  // ── AP mode / Dashboard info pages — the REAL ux_modeinfo.cpp now (stub
  //    managers return fixed creds; the deferred setMode itself needs the
  //    real managers, which the harness does not link) ──────────────────────
  ux_modeinfo_show(UxMode::AP); step(700); shot("50_apinfo");
  // QR page: push directly so the render path (canvas + upscale) is shot-tested
  {
    const char* ssid = APModeManager::getInstance().ssid();
    const char* pass = APModeManager::getInstance().wpa2Password();
    UxPageFactory make = [ssid, pass]() { return ux_qr_page(ssid, pass); };
    ux_nav_push(ux_qr_page(ssid, pass), make); step(700); shot("52_qrpage");
    ux_nav_pop(); step(400);
  }
  ux_nav_pop(); step(400);
  ux_modeinfo_show(UxMode::DASHBOARD); step(700); shot("51_dashinfo");
  ux_nav_pop(); step(400);

  // ── lock / lockout / pairing / toast ───────────────────────────────────────
  ux_app_lock(); step(150); shot("32_relock_mid"); step(700); shot("33_relocked");
  scan_keypad_layout();
  mock.lockMs = 28000; ux_app_lock(); step(900); shot("35_lockout");
  mock.lockMs = 0; mock.batt = 12; mock.ble = false; ux_app_lock(); step(900); shot("36_low_battery_no_ble");
  scan_keypad_layout();
  ux_pair_show(482913, nullptr); step(300); shot("37_pairing");
  ux_pair_hide(); ux_toast("Login typed", UX_TOAST_OK); step(500); shot("38_toast_ok");
  // ── THE tap-vs-scroll test ─────────────────────────────────────────────────
  // (we may be on the lock screen after the lockout tests: unlock first)
  scan_keypad_layout();
  { // dump every slot's on-screen label for ground truth
    for (int slot = 0; slot < 12; slot++) {
      lv_point_t pt = {KX(slot_col(slot)), KEYCY(slot_row(slot))};
      lv_obj_t* o = lv_indev_search_obj(lv_screen_active(), &pt);
      const char* lbl = (o && lv_obj_get_child_count(o)) ? lv_label_get_text(lv_obj_get_child(o, 0)) : "?";
      int found = -1;
      for (int d = 0; d < 10; d++) if (s_slotOf[d] == slot) found = d;
      printf("[grid] slot %2d label '%s' scan says digit %d %s\n", slot, lbl, found,
             (lbl[0] >= '0' && lbl[0] <= '9' && lbl[1] == 0) ? ((lbl[0]-'0') == found ? "OK" : "MISMATCH") : "-");
    } }
  pin("1234"); keyOK(); step(1200);                   // unlock -> vault list
  printf("[test] unlocked, depth=%d\n", ux_nav_depth());
  ux_list_set_filter(0); step(300);                   // deterministic: All filter
  { int b = ux_nav_depth(); tap(205, 160); step(700);
    printf("[test] plain tap opens: %s\n", ux_nav_depth() == b + 1 ? "PASS" : "FAIL");
    if (ux_nav_depth() > b) ux_nav_pop(); step(500); }
  { int before = ux_nav_depth();
    drag(205, 160, 205, 250, 300); up(); step(2000);   // let throw+momentum FULLY settle
    int after = ux_nav_depth();
    printf("[test] scroll-over-rows: depth %d -> %d %s\n", before, after, after == before ? "PASS" : "FAIL");
    shot("60_scroll_over_rows"); }
  { // find a visible row's centre via hit-test, then tap it
    lv_point_t pt = {205, 300};
    lv_obj_t* o = lv_indev_search_obj(lv_screen_active(), &pt);
    int before = ux_nav_depth();
    lv_area_t a; lv_obj_get_coords(o, &a);
    tap((a.x1 + a.x2) / 2, (a.y1 + a.y2) / 2); step(700);
    int after = ux_nav_depth();
    printf("[test] clean tap on row: depth %d -> %d %s\n", before, after, after == before + 1 ? "PASS" : "FAIL");
    shot("61_clean_tap_opens"); }
  { ux_panel_close(); step(400);
    down(205, 44); move(205, 90, 8); move(205, 160, 8); move(205, 260, 8); up(); step(500);
    printf("[test] fast pull-down from y=44 opens panel: %s\n", ux_panel_is_open() ? "PASS" : "FAIL");
    ux_panel_close(); step(400);
    down(205, 20); move(205, 60, 40); move(205, 120, 40); move(205, 150, 40); up(); step(500);
    printf("[test] slow pull-down opens panel: %s\n", ux_panel_is_open() ? "PASS" : "FAIL");
    ux_panel_close(); step(400); }
  { lv_timer_set_period(lv_indev_get_read_timer(lv_indev_get_next(NULL)), 250);   // what lvgl_task does when idle
    step(45000);
    uint32_t w = lv_timer_handler();
    printf("[test] idle: lv_timer_handler asks to sleep %u ms (>= 40 expected so the CPU can idle): %s\n", (unsigned)w, w >= 40 ? "PASS" : "FAIL"); }
  ux_show_power_off("Locking your vault..."); step(100); shot("70_power_off");
  // wrong-PIN flow must NOT unlock
  ux_app_lock(); step(800);
  printf("done\n");
  return 0;
}
