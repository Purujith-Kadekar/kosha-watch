#include "ux_screens.h"
#include "ux_widgets.h"
#include "ux_nav.h"
#include "haptic_manager.h"
#include <string.h>
#include <stdio.h>
#include <math.h>
#include <stdlib.h>
#ifdef ARDUINO
#include <esp_random.h>          // esp_random() — hardware RNG (esp_system.h no longer exports it in IDF 5.x)
#else
// host test harness: rand() keeps the scrambled-keypad screenshots reproducible
#include <time.h>
static inline uint32_t esp_random() { static bool seeded = false; if (!seeded) { srand((unsigned)time(nullptr)); seeded = true; } return (uint32_t)rand(); }
#endif

// ═════════════════════════════════════════════════════════════════════════════
//  Lock screen — PORTRAIT: clock block on top, PIN dots, keypad below.
//  The keypad digits are SCRAMBLED every time this page is built (every lock,
//  every boot, every wake): a shoulder-surfer or smudge attack can't learn
//  anything from finger positions, because the positions change each time.
// ═════════════════════════════════════════════════════════════════════════════
static const int KEY_W = 104, KEY_H = 56, KEY_GAP = 12;
static const int MAX_PIN = 8, MIN_PIN = 4;

// Keypad origin: 3 columns centred in the 410-wide canvas; rows sized to fit
// the 502-px portrait canvas WITH the clock block above (verified:
// 240 + 4*56 + 3*12 = 500 <= 502).
static const int PAD_X = (UX_W - 3 * KEY_W - 2 * KEY_GAP) / 2;
static const int PAD_Y = 240;

struct LockUI {
  char pin[MAX_PIN + 1];
  int len;
  bool busy;
  bool shaking;
  int lastMinute;
  bool last12h;
  int lastLock;
  uint8_t keyDigit[12];                              // slot -> digit (slot 10 = back, 11 = OK fixed)
  lv_obj_t* page;
  lv_obj_t* timeRow;                                 // centred flex row: big digits + AM/PM
  lv_obj_t* timeLbl;
  lv_obj_t* timeSub;                                 // AM/PM, smaller, right of the digits
  lv_obj_t* dateLbl;
  lv_obj_t* dotsBox;
  lv_obj_t* dots[MAX_PIN];
  lv_obj_t* hint;
  lv_obj_t* ok;
  lv_obj_t* back;
  lv_obj_t* battIcon;
  lv_obj_t* battTxt;
  lv_obj_t* ble;
  lv_obj_t* keys[10];
  lv_timer_t* unlockTimer;                           // pending key derivation (must die with the page)
  lv_timer_t* tick;
};

static const char* DAYS[7]   = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
static const char* MONTHS[12] = {"Jan","Feb","Mar","Apr","May","Jun","Jul","Aug","Sep","Oct","Nov","Dec"};

static void set_hint(LockUI* u, const char* text, lv_color_t c) {
  lv_label_set_text(u->hint, text);
  lv_obj_set_style_text_color(u->hint, c, 0);
}

static void idle_hint(LockUI* u) {
  uint32_t lockMs = ux_backend().lockoutRemainingMs();
  if (lockMs > 0) {
    char b[40]; snprintf(b, sizeof(b), "Locked \xC2\xB7 %us", (unsigned)((lockMs + 999) / 1000));
    set_hint(u, b, ux_pal.danger);
    return;
  }
  set_hint(u, ux_backend().restoreMode() ? "Enter your vault PIN" : "Enter PIN", ux_pal.text3);
}

static void draw_dots(LockUI* u, lv_color_t filled) {
  int slots = u->len < MIN_PIN ? MIN_PIN : u->len;
  for (int i = 0; i < MAX_PIN; i++) {
    lv_obj_t* d = u->dots[i];
    if (i >= slots) { lv_obj_add_flag(d, LV_OBJ_FLAG_HIDDEN); continue; }
    lv_obj_remove_flag(d, LV_OBJ_FLAG_HIDDEN);
    bool on = i < u->len;
    lv_obj_set_style_bg_color(d, filled, 0);
    lv_obj_set_style_bg_opa(d, on ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_color(d, on ? filled : ux_pal.text3, 0);
  }
  // OK key lights up once the PIN is long enough
  bool ready = u->len >= MIN_PIN && !u->busy;
  lv_obj_set_style_bg_color(u->ok, ready ? ux_pal.accent : ux_pal.surface, 0);
  lv_obj_t* ic = lv_obj_get_child(u->ok, 0);
  if (ic) lv_obj_set_style_text_color(ic, ready ? ux_pal.on_accent : ux_pal.text3, 0);
}

static void refresh_clock(LockUI* u, bool force) {
  UxClock c = ux_backend().now();
  int mm = c.valid ? c.hour * 60 + c.minute : -1;
  bool t12 = ux_backend().time12h();
  if (!force && mm == u->lastMinute && t12 == u->last12h) return;
  u->lastMinute = mm;
  u->last12h = t12;
  if (c.valid) {
    // Big digits + small AM/PM (12h mode). The suffix label is hidden in 24h.
    char digits[16], sub[8];
    ux_format_time(digits, sizeof(digits), c.hour, c.minute, sub, sizeof(sub));
    lv_label_set_text(u->timeLbl, digits);
    if (sub[0]) {
      lv_obj_remove_flag(u->timeSub, LV_OBJ_FLAG_HIDDEN);
      lv_label_set_text(u->timeSub, sub);
    } else {
      lv_obj_add_flag(u->timeSub, LV_OBJ_FLAG_HIDDEN);
    }
    lv_label_set_text_fmt(u->dateLbl, "%s %d %s", DAYS[c.weekday % 7], c.day, MONTHS[(c.month + 11) % 12]);
  } else {
    lv_label_set_text(u->timeLbl, "--:--");
    lv_obj_add_flag(u->timeSub, LV_OBJ_FLAG_HIDDEN);
    lv_label_set_text(u->dateLbl, "Time not set");
  }
}


static void status_update(LockUI* u) {
  refresh_clock(u, false);
  uint32_t lockMs = ux_backend().lockoutRemainingMs();
  int sec = (int)((lockMs + 999) / 1000);
  if (!u->busy && !u->shaking && (sec != u->lastLock)) { u->lastLock = sec; idle_hint(u); }
  int pct = ux_backend().batteryPercent();
  lv_label_set_text_fmt(u->battTxt, "%d%%", pct);
  lv_label_set_text(u->battIcon, ux_backend().charging() ? UX_I_BOLT :
                    pct > 87 ? UX_I_BATT_FULL : pct > 62 ? UX_I_BATT_3Q : pct > 37 ? UX_I_BATT_HALF : pct > 12 ? UX_I_BATT_1Q : UX_I_BATT_EMPTY);
  lv_obj_set_style_text_color(u->battIcon, ux_backend().charging() ? ux_pal.ok : (pct <= 15 ? ux_pal.danger : ux_pal.text2), 0);
  if (ux_backend().bleConnected()) lv_obj_remove_flag(u->ble, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(u->ble, LV_OBJ_FLAG_HIDDEN);
}

static void tick_cb(lv_timer_t* t) { status_update((LockUI*)lv_timer_get_user_data(t)); }

// ── wrong-PIN shake ──────────────────────────────────────────────────────────
static void shake_exec(void* var, int32_t v) {
  LockUI* u = (LockUI*)var;
  float t = v / 1000.0f;
  int x = (int)(16.0f * sinf(t * 3.0f * 3.14159f * 2.0f) * (1.0f - t));
  lv_obj_set_style_translate_x(u->dotsBox, x, 0);
}
static void shake_done(lv_anim_t* a) {
  LockUI* u = (LockUI*)a->var;
  lv_obj_set_style_translate_x(u->dotsBox, 0, 0);
  u->shaking = false;
  memset(u->pin, 0, sizeof(u->pin));
  u->len = 0;
  draw_dots(u, ux_pal.text);
  u->lastLock = -1;
}
static void start_shake(LockUI* u) {
  u->shaking = true;
  lv_anim_t a; lv_anim_init(&a);
  lv_anim_set_var(&a, u);
  lv_anim_set_exec_cb(&a, shake_exec);
  lv_anim_set_values(&a, 0, 1000);
  lv_anim_set_duration(&a, 420);
  lv_anim_set_completed_cb(&a, shake_done);
  lv_anim_start(&a);
}

// ── unlock ───────────────────────────────────────────────────────────────────
static void do_unlock_cb(lv_timer_t* t) {
  LockUI* u = (LockUI*)lv_timer_get_user_data(t);
  lv_timer_delete(t);
  u->unlockTimer = nullptr;
  UxUnlockResult r = ux_backend().unlock(u->pin);
  switch (r.status) {
    case UxUnlock::Ok: {
      ux_backend().beep(UxBeep::Ok);
      haptics.play(UxHaptic::Ok);
      memset(u->pin, 0, sizeof(u->pin)); u->len = 0;
      lv_obj_t* list = ux_list_page();
      ux_nav_unlock_to(list);
      if (r.error && r.error[0]) ux_toast(r.error, UX_TOAST_ERROR);   // e.g. vault could not be decrypted
      return;
    }
    case UxUnlock::Wrong: {
      ux_backend().beep(UxBeep::Error);
      haptics.play(UxHaptic::Error);
      char b[40];
      if (r.lockMs > 0) snprintf(b, sizeof(b), "Locked \xC2\xB7 %us", (unsigned)((r.lockMs + 999) / 1000));
      else              snprintf(b, sizeof(b), "Wrong PIN \xC2\xB7 %d failed", r.fails);
      set_hint(u, b, ux_pal.danger);
      draw_dots(u, ux_pal.danger);
      u->busy = false;
      start_shake(u);
      return;
    }
    case UxUnlock::Locked: {
      ux_backend().beep(UxBeep::Error);
      haptics.play(UxHaptic::Error);
      memset(u->pin, 0, sizeof(u->pin)); u->len = 0;
      u->busy = false; u->lastLock = -1;
      draw_dots(u, ux_pal.text); idle_hint(u);
      return;
    }
    default: {
      ux_backend().beep(UxBeep::Error);
      haptics.play(UxHaptic::Error);
      set_hint(u, r.error && r.error[0] ? r.error : "Could not unlock", ux_pal.danger);
      memset(u->pin, 0, sizeof(u->pin)); u->len = 0;
      u->busy = false;
      draw_dots(u, ux_pal.text);
      return;
    }
  }
}

static void submit(LockUI* u) {
  if (u->busy || u->shaking) return;
  if (ux_backend().lockoutRemainingMs() > 0) { ux_backend().beep(UxBeep::Error); idle_hint(u); return; }
  if (u->len < MIN_PIN) {
    ux_backend().beep(UxBeep::Error);
    set_hint(u, "Use at least 4 digits", ux_pal.warn);
    return;
  }
  u->busy = true;
  set_hint(u, "Unlocking\xE2\x80\xA6", ux_pal.text2);
  draw_dots(u, ux_pal.accent);
  u->unlockTimer = lv_timer_create(do_unlock_cb, 70, u);              // let the "Unlocking" frame render first (key derivation blocks)
}

static LockUI* g_lock = nullptr;                     // the single live lock page (if any)

// 12/24-hour mode or time zone changed (Settings): repaint the live clock.
void ux_lock_refresh_clock() {
  if (g_lock) refresh_clock(g_lock, true);
}

// Test hook (also harmless on-device): which keypad slot currently shows the
// given digit. The harness uses it to drive the SCRAMBLED keypad.
int ux_lock_slot_of(int digit) {
  if (!g_lock || digit < 0 || digit > 9) return -1;
  for (int slot = 0; slot < 10; slot++) if (g_lock->keyDigit[slot] == digit) return slot;
  return -1;
}

static void key_action(void* ctx) {
  LockUI* u = g_lock;
  if (!u || u->busy || u->shaking) return;
  intptr_t slot = (intptr_t)ctx;
  intptr_t code = (slot < 10) ? u->keyDigit[slot] : slot;   // translate slot -> digit

  if (code <= 9) {
    if (ux_backend().lockoutRemainingMs() > 0) { ux_backend().beep(UxBeep::Error); haptics.play(UxHaptic::Error); return; }
    if (u->len < MAX_PIN) { u->pin[u->len++] = (char)('0' + code); u->pin[u->len] = 0; }
    ux_backend().beep(UxBeep::Tick);
    haptics.play(UxHaptic::Tick);
    draw_dots(u, ux_pal.text);
    if (u->len == 1) idle_hint(u);
  } else if (code == 10) {
    if (u->len > 0) { u->pin[--u->len] = 0; }
    ux_backend().beep(UxBeep::Tick);
    haptics.play(UxHaptic::Tick);
    draw_dots(u, ux_pal.text);
  } else {
    submit(u);
  }
}

static void key_long_cb(lv_event_t* e) {             // hold backspace: clear all
  if (lv_event_get_code(e) != LV_EVENT_LONG_PRESSED) return;
  LockUI* u = (LockUI*)lv_event_get_user_data(e);
  if (!u || u->busy || u->shaking) return;
  memset(u->pin, 0, sizeof(u->pin)); u->len = 0;
  draw_dots(u, ux_pal.text); idle_hint(u);
  ux_backend().beep(UxBeep::Tick);
  haptics.play(UxHaptic::Tick);
}

static lv_obj_t* make_key(LockUI* u, lv_obj_t* parent, int col, int row, const char* text,
                          const lv_font_t* f, intptr_t slot) {
  lv_obj_t* k = lv_obj_create(parent);
  lv_obj_remove_style_all(k);
  lv_obj_add_style(k, &ux_st_key, 0);
  lv_obj_add_style(k, &ux_st_key_pr, LV_STATE_PRESSED);
  lv_obj_set_size(k, KEY_W, KEY_H);
  lv_obj_set_pos(k, PAD_X + col * (KEY_W + KEY_GAP), PAD_Y + row * (KEY_H + KEY_GAP));
  lv_obj_remove_flag(k, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_flag(k, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_style_transform_pivot_x(k, KEY_W / 2, 0);
  lv_obj_set_style_transform_pivot_y(k, KEY_H / 2, 0);
  lv_obj_t* l = lv_label_create(k);
  lv_label_set_text(l, text);
  lv_obj_set_style_text_font(l, f, 0);
  lv_obj_center(l);
  ux_tappable(k, key_action, (void*)slot);           // tap gate + haptic handled inside
  if (slot == 10) lv_obj_add_event_cb(k, key_long_cb, LV_EVENT_LONG_PRESSED, u);
  return k;
}

static void page_delete_cb(lv_event_t* e) {
  LockUI* u = (LockUI*)lv_event_get_user_data(e);
  if (u->tick) lv_timer_delete(u->tick);
  if (u->unlockTimer) lv_timer_delete(u->unlockTimer);
  if (g_lock == u) g_lock = nullptr;
  memset(u->pin, 0, sizeof(u->pin));
  delete u;
}

lv_obj_t* ux_lock_page() {
  LockUI* u = new LockUI();
  memset(u, 0, sizeof(*u));
  u->lastMinute = -2; u->lastLock = -1; u->last12h = false;
  g_lock = u;
  lv_obj_t* page = ux_nav_new_page();
  u->page = page;

  // ── scramble the digits ──────────────────────────────────────────────────
  // Fisher-Yates with a seed from esp_random (hardware RNG). ALL ten digits
  // scramble, including 0 — a partial scramble would leak "the bottom-middle
  // key is always 0" to a shoulder-surfer over time. Slot 9 (bottom middle)
  // gets whatever digit lands there, like every other slot.
  for (int i = 0; i < 10; i++) u->keyDigit[i] = (uint8_t)i;
  for (int i = 9; i > 0; i--) {
    int j = (int)(esp_random() % (uint32_t)(i + 1));
    uint8_t t = u->keyDigit[i]; u->keyDigit[i] = u->keyDigit[j]; u->keyDigit[j] = t;
  }

  // ── status row (battery + Bluetooth), clear of the glass arcs ──
  // Inset matches the title bar's safe inset so neither the battery text nor
  // the Bluetooth icon can sit under the rounded glass (was 34 px — under it).
  const int ST = ux_safe_x() < 24 ? 24 : ux_safe_x();
  u->battIcon = ux_icon(page, UX_I_BATT_3Q, UX_ICON_S, ux_pal.text2);
  lv_obj_align(u->battIcon, LV_ALIGN_TOP_RIGHT, -ST - 8, 14);
  u->battTxt = ux_label(page, "--", UX_F_CAPTION, ux_pal.text2);
  lv_obj_align(u->battTxt, LV_ALIGN_TOP_RIGHT, -ST - 8 - 42, 12);
  u->ble = ux_icon(page, UX_I_BLUETOOTH, UX_ICON_S, ux_pal.accent);
  lv_obj_align(u->ble, LV_ALIGN_TOP_LEFT, ST + 8, 14);
  lv_obj_add_flag(u->ble, LV_OBJ_FLAG_HIDDEN);

  // ── top: clock + date ──
  // 12h mode appends a small AM/PM to the RIGHT of the big digits, inside a
  // centred flex row — the whole group stays optically centred and the suffix
  // can never end up detached or under the glass arc (v5.7: it used to be a
  // separately positioned label at a fixed x, overlapping the digits).
  u->timeRow = ux_plain(page, 0, 40, UX_W, 64);
  lv_obj_set_flex_flow(u->timeRow, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(u->timeRow, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(u->timeRow, 6, 0);
  u->timeLbl = ux_label(u->timeRow, "00:00", UX_F_CLOCK, ux_pal.text);
  u->timeSub = ux_label(u->timeRow, "", UX_F_SMALL, ux_pal.text2);
  lv_obj_add_flag(u->timeSub, LV_OBJ_FLAG_HIDDEN);
  u->dateLbl = ux_label(page, "", UX_F_SMALL, ux_pal.text2);
  lv_obj_set_width(u->dateLbl, UX_W);
  lv_obj_set_style_text_align(u->dateLbl, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_set_pos(u->dateLbl, 0, 128);

  // ── PIN dots ──
  u->dotsBox = ux_plain(page, 0, 168, UX_W, 20);
  lv_obj_set_flex_flow(u->dotsBox, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(u->dotsBox, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(u->dotsBox, 14, 0);
  for (int i = 0; i < MAX_PIN; i++) {
    lv_obj_t* d = lv_obj_create(u->dotsBox);
    lv_obj_remove_style_all(d);
    lv_obj_set_size(d, 16, 16);
    lv_obj_set_style_radius(d, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(d, 2, 0);
    lv_obj_remove_flag(d, LV_OBJ_FLAG_CLICKABLE);
    u->dots[i] = d;
  }

  u->hint = ux_label(page, "", UX_F_SMALL, ux_pal.text3);
  lv_obj_set_size(u->hint, UX_W, lv_font_get_line_height(UX_F_SMALL));
  lv_obj_set_style_text_align(u->hint, LV_TEXT_ALIGN_CENTER, 0);
  lv_label_set_long_mode(u->hint, LV_LABEL_LONG_DOT);
  lv_obj_set_pos(u->hint, 0, 200);

  // ── keypad (scrambled digits) ──
  // Slots 0..8 fill the 3x3 grid; slot 9 sits bottom-middle (where "0" lives
  // on a phone keypad). Backspace is bottom-left, OK bottom-right.
  char one[2] = {0, 0};
  for (int slot = 0; slot < 9; slot++) {
    one[0] = (char)('0' + u->keyDigit[slot]);
    u->keys[slot] = make_key(u, page, slot % 3, slot / 3, one, UX_F_KEYPAD, slot);
  }
  one[0] = (char)('0' + u->keyDigit[9]);
  u->keys[9] = make_key(u, page, 1, 3, one, UX_F_KEYPAD, 9);
  u->back = make_key(u, page, 0, 3, UX_I_BACKSPACE, UX_ICON_M, 10);
  u->ok = make_key(u, page, 2, 3, UX_I_CHECK, UX_ICON_M, 11);
  lv_obj_set_style_text_color(lv_obj_get_child(u->back, 0), ux_pal.text2, 0);

  draw_dots(u, ux_pal.text);
  idle_hint(u);
  refresh_clock(u, true);
  status_update(u);
  u->tick = lv_timer_create(tick_cb, 500, u);
  lv_obj_add_event_cb(page, page_delete_cb, LV_EVENT_DELETE, u);
  return page;
}
