#include "ux_screens.h"
#include "ux_widgets.h"
#include "ux_nav.h"
#include "ux_theme.h"
#include "haptic_manager.h"
#include <string.h>
#include <stdio.h>

// ═════════════════════════════════════════════════════════════════════════════
//  Settings — a normal pushed page (swipe from the left edge to go back).
//
//  v5.7 LAYOUT REWORK (the "names overflow, boxes are clumsy" report):
//  every setting is now ONE full-width row card with the NAME on the left and
//  the CURRENT VALUE on the right, both vertically centred, single line with
//  dot-ellipsis. Chip rows sit UNDER their row card and WRAP (never scroll
//  sideways off-canvas). Long names are shortened: "Air-Gapped" etc. stay,
//  "Vibration feedback" -> "Vibration". Sections are separated by a caption,
//  not boxes, so the page reads as a list, not a pile of frames.
//
//  Settings (everything from the old firmware + the new ones):
//    Theme (4) · Auto-lock (6) · Haptics · Brightness slider
//    Clock: 12/24-hour + time-zone stepper · Screen timeout
//    Change PIN (keypad dialog) · Set time (serial) · About
//    Factory reset (confirmation dialog, red)
// ═════════════════════════════════════════════════════════════════════════════

struct SetUI {
  SetUI* below;                                   // settings page this one was opened from
  lv_obj_t* page;
  lv_obj_t* scroll;
  lv_obj_t* themeChips[4];
  lv_obj_t* lockChips[6];
  lv_obj_t* hapticsChip;
  lv_obj_t* clockChips[2];
  lv_obj_t* tzVal;
  lv_obj_t* timeoutChips[5];
  lv_obj_t* brightSlider;
  lv_obj_t* brightVal;
  lv_obj_t* themeVal;
  lv_obj_t* lockVal;
  lv_obj_t* timeoutVal;
};

static const char* THEME_NAMES[4] = {"Air-Gapped", "Mono", "Emerald", "Sunlight"};
static const uint32_t LOCK_CHOICES[6] = {15000, 30000, 60000, 120000, 300000, 0};   // 15 s..5 m / never
static const char* LOCK_NAMES[6] = {"15 s", "30 s", "1 min", "2 min", "5 min", "Never"};
static const uint32_t TIMEOUT_CHOICES[5] = {15000, 30000, 60000, 120000, 300000};   // idle -> DIM
static const char* TIMEOUT_NAMES[5] = {"15 s", "30 s", "1 min", "2 min", "5 min"};

static SetUI* g_set = nullptr;

// ── building blocks ──────────────────────────────────────────────────────────
// v5.8 LAYOUT REWRITE. Every row is now a FLEX container, so the name, the
// value and the chevron share the row's width by construction instead of by
// hand-picked widths that overlapped (name 200 + value 150 in a 346 px row),
// and rows have real vertical gaps (pad_row on the list) instead of touching.
//  * 20 px side margin (ROW_W = 370)   * rows >= 64 px tall   * chips 48 px tall
//  * touch targets >= 48 px            * nothing positioned with magic offsets
static const int ROW_W  = UX_W - 40;     // 370
static const int ROW_H  = 64;            // single-line row
static const int ROW_H2 = 72;            // two-line (title + hint) row
static const int PAD_X  = 18;
static const int CHIP_H = 48;

// section caption (no box), left-aligned with the cards
static void section_label(lv_obj_t* parent, const char* text) {
  lv_obj_t* l = ux_label(parent, text, UX_F_CAPTION, ux_pal.text3);
  lv_obj_set_width(l, ROW_W);
  lv_obj_set_style_pad_left(l, 6, 0);
  lv_obj_set_style_pad_top(l, 14, 0);
}

// full-width card that lays its children out in a row, centred vertically
static lv_obj_t* row_card(lv_obj_t* parent, int minH) {
  lv_obj_t* c = ux_card(parent, ROW_W, minH);
  lv_obj_set_height(c, LV_SIZE_CONTENT);
  lv_obj_set_style_min_height(c, minH, 0);
  lv_obj_set_flex_flow(c, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(c, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_hor(c, PAD_X, 0);
  lv_obj_set_style_pad_ver(c, 10, 0);
  lv_obj_set_style_pad_column(c, 12, 0);
  return c;
}

// ONE setting row: name left (takes all spare width, ellipsises), value right.
static lv_obj_t* setting_row(lv_obj_t* parent, const char* name, const char* value) {
  lv_obj_t* card = row_card(parent, ROW_H);
  lv_obj_t* n = ux_label(card, name, UX_F_BODY, ux_pal.text);
  lv_obj_set_flex_grow(n, 1);
  lv_label_set_long_mode(n, LV_LABEL_LONG_DOT);
  lv_obj_t* v = ux_label(card, value, UX_F_SMALL, ux_pal.text2);
  lv_obj_set_style_text_align(v, LV_TEXT_ALIGN_RIGHT, 0);
  return v;
}

// action row (whole card tappable): title + hint stacked on the left, chevron right
static lv_obj_t* action_row(lv_obj_t* parent, const char* name, const char* sub,
                            UxTapFn fn, void* ctx = nullptr) {
  lv_obj_t* card = row_card(parent, (sub && sub[0]) ? ROW_H2 : ROW_H);
  lv_obj_t* col = ux_plain(card, 0, 0, 10, 10);
  lv_obj_set_size(col, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
  lv_obj_set_flex_grow(col, 1);
  lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_row(col, 3, 0);
  lv_obj_t* n = ux_label(col, name, UX_F_BODY_B, ux_pal.text);
  lv_obj_set_width(n, LV_PCT(100));
  lv_label_set_long_mode(n, LV_LABEL_LONG_DOT);
  if (sub && sub[0]) {
    lv_obj_t* s = ux_label(col, sub, UX_F_CAPTION, ux_pal.text3);
    lv_obj_set_width(s, LV_PCT(100));
    lv_label_set_long_mode(s, LV_LABEL_LONG_DOT);
  }
  ux_icon(card, UX_I_CHEV_R, UX_ICON_S, ux_pal.text3);
  ux_tappable(card, fn, ctx);
  return card;
}

// on/off row: name left, switch right; the whole card is the touch target
static lv_obj_t* switch_row(lv_obj_t* parent, const char* name, UxTapFn fn) {
  lv_obj_t* card = row_card(parent, ROW_H);
  lv_obj_t* n = ux_label(card, name, UX_F_BODY, ux_pal.text);
  lv_obj_set_flex_grow(n, 1);
  lv_label_set_long_mode(n, LV_LABEL_LONG_DOT);
  lv_obj_t* sw = lv_switch_create(card);
  lv_obj_set_size(sw, 60, 34);
  lv_obj_remove_flag(sw, LV_OBJ_FLAG_CLICKABLE);       // taps go to the card (bigger target)
  lv_obj_set_style_bg_color(sw, ux_pal.surface2, LV_PART_MAIN);
  lv_obj_set_style_bg_color(sw, ux_pal.accent, (lv_style_selector_t)LV_PART_INDICATOR | LV_STATE_CHECKED);
  lv_obj_set_style_bg_color(sw, ux_pal.text, LV_PART_KNOB);
  ux_tappable(card, fn, nullptr);
  return sw;
}

// slider inside its own card, full width, with a knob big enough to grab
static lv_obj_t* slider_row(lv_obj_t* parent) {
  lv_obj_t* card = row_card(parent, 60);
  lv_obj_t* sl = lv_slider_create(card);
  lv_obj_set_width(sl, LV_PCT(100));
  lv_obj_set_height(sl, 14);
  lv_obj_set_style_pad_all(sl, 8, LV_PART_KNOB);
  lv_obj_set_style_bg_color(sl, ux_pal.surface2, LV_PART_MAIN);
  lv_obj_set_style_bg_color(sl, ux_pal.accent, LV_PART_INDICATOR);
  lv_obj_set_style_bg_color(sl, ux_pal.text, LV_PART_KNOB);
  return sl;
}

// [ - ]   value   [ + ] — big buttons, value centred between them
static void stepper_row(lv_obj_t* parent, lv_obj_t** valOut, UxTapFn fn) {
  lv_obj_t* row = ux_plain(parent, 0, 0, ROW_W, 10);
  lv_obj_set_height(row, LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(row, 10, 0);
  for (int i = 0; i < 3; i++) {
    if (i == 1) {
      lv_obj_t* v = ux_label(row, "UTC", UX_F_BODY_B, ux_pal.text);
      lv_obj_set_flex_grow(v, 1);
      lv_obj_set_style_text_align(v, LV_TEXT_ALIGN_CENTER, 0);
      *valOut = v;
      continue;
    }
    lv_obj_t* k = ux_card(row, 96, 52);
    lv_obj_t* l = ux_label(k, i == 0 ? "-" : "+", UX_F_BODY_B, ux_pal.text);
    lv_obj_center(l);
    ux_tappable(k, fn, (void*)(intptr_t)(i == 0 ? -1 : 1));
  }
}

// chip row that WRAPS under its setting row. `perLine` chips share each line
// equally (explicit widths — LVGL's flex wrap miscounts items that use
// flex_grow, which is what pushed chips off the canvas before). Chips are
// 48 px tall, so they are real touch targets, and every line ends flush with
// the cards above/below it.
static void chiprow(lv_obj_t* parent, const char* const* names, int n, lv_obj_t** out,
                    UxTapFn fn, int perLine = 3) {
  const int GAP = 8;
  const int CW = (ROW_W - (perLine - 1) * GAP) / perLine;
  lv_obj_t* row = ux_plain(parent, 0, 0, ROW_W, 10);
  lv_obj_set_height(row, LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW_WRAP);
  lv_obj_set_style_pad_column(row, GAP, 0);
  lv_obj_set_style_pad_row(row, GAP, 0);
  lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
  for (int i = 0; i < n; i++) {
    lv_obj_t* c = lv_obj_create(row);
    lv_obj_remove_style_all(c);
    lv_obj_add_style(c, &ux_st_chip, 0);
    lv_obj_add_style(c, &ux_st_chip_on, LV_STATE_CHECKED);
    lv_obj_set_size(c, CW, CHIP_H);
    lv_obj_set_style_pad_all(c, 0, 0);
    lv_obj_set_flex_flow(c, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(c, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(c, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(c, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t* l = lv_label_create(c);                  // colour + font come from the chip style
    lv_label_set_text(l, names[i]);
    ux_tappable(c, fn, (void*)(intptr_t)i);
    out[i] = c;
  }
}

// ── refresh: sync every row value + chip state ───────────────────────────────
static void refresh(SetUI* u) {
  UxBackend& be = ux_backend();
  if (u->lockVal) {                              // vault page: only the auto-lock row has state
    const uint32_t al = be.autoLockMs();
    const char* s = "Never";
    for (int i = 0; i < 6; i++) {
      if (LOCK_CHOICES[i] == al) { lv_obj_add_state(u->lockChips[i], LV_STATE_CHECKED); s = LOCK_NAMES[i]; }
      else lv_obj_remove_state(u->lockChips[i], LV_STATE_CHECKED);
    }
    lv_label_set_text(u->lockVal, s);
  }
  if (!u->themeVal) return;                      // no display rows on this page
  uint8_t theme = be.themeId();
  if (theme > 3) theme = 0;
  for (int i = 0; i < 4; i++) {
    if (i == theme) lv_obj_add_state(u->themeChips[i], LV_STATE_CHECKED);
    else            lv_obj_remove_state(u->themeChips[i], LV_STATE_CHECKED);
  }
  lv_label_set_text(u->themeVal, THEME_NAMES[theme]);
  if (be.hapticsEnabled()) lv_obj_add_state(u->hapticsChip, LV_STATE_CHECKED);
  else                     lv_obj_remove_state(u->hapticsChip, LV_STATE_CHECKED);
  if (be.time12h()) lv_obj_add_state(u->clockChips[0], LV_STATE_CHECKED);
  else              lv_obj_add_state(u->clockChips[1], LV_STATE_CHECKED);
  // time zone: "UTC+5:30" style
  int tz = be.tzOffsetMin();
  char tb[20];
  if (tz == 0) snprintf(tb, sizeof(tb), "UTC");
  else {
    int a = tz < 0 ? -tz : tz;
    snprintf(tb, sizeof(tb), "UTC%s%d:%02d", tz < 0 ? "-" : "+", a / 60, a % 60);
  }
  lv_label_set_text(u->tzVal, tb);
  uint32_t to = be.screenTimeoutMs();
  bool toMatched = false;
  for (int i = 0; i < 5; i++) {
    if (TIMEOUT_CHOICES[i] == to) { lv_obj_add_state(u->timeoutChips[i], LV_STATE_CHECKED); toMatched = true; }
    else                          lv_obj_remove_state(u->timeoutChips[i], LV_STATE_CHECKED);
  }
  if (!toMatched) lv_obj_add_state(u->timeoutChips[0], LV_STATE_CHECKED);   // show something sane
  { const char* s = TIMEOUT_NAMES[0];
    for (int i = 0; i < 5; i++) if (TIMEOUT_CHOICES[i] == to) s = TIMEOUT_NAMES[i];
    lv_label_set_text(u->timeoutVal, s); }
  lv_slider_set_value(u->brightSlider, be.brightness(), LV_ANIM_OFF);
  char bb[12]; snprintf(bb, sizeof(bb), "%d%%", be.brightness() * 100 / 255);
  lv_label_set_text(u->brightVal, bb);
}

// ── actions ──────────────────────────────────────────────────────────────────
static void theme_action(void* ctx) {
  if (!g_set) return;
  uint8_t id = (uint8_t)(intptr_t)ctx;
  if (ux_backend().setThemeId(id)) {
    haptics.play(UxHaptic::Tick);
    refresh(g_set);                 // row values follow the palette change too
  }
}

static void lock_action(void* ctx) {
  if (!g_set) return;
  int i = (int)(intptr_t)ctx;
  ux_backend().setAutoLockMs(LOCK_CHOICES[i]);
  haptics.play(UxHaptic::Tick);
  refresh(g_set);
}

static void haptics_action(void*) {
  if (!g_set) return;
  UxBackend& be = ux_backend();
  be.setHapticsEnabled(!be.hapticsEnabled());
  if (be.hapticsEnabled()) haptics.play(UxHaptic::Ok);   // confirm with the new setting
  refresh(g_set);
}

static void bright_cb(lv_event_t* e) {
  if (!g_set) return;
  int v = lv_slider_get_value((lv_obj_t*)lv_event_get_target(e));
  ux_backend().setBrightness(v);
  char bb[12]; snprintf(bb, sizeof(bb), "%d%%", v * 100 / 255);
  lv_label_set_text(g_set->brightVal, bb);
}

static void clock_action(void* ctx) {
  if (!g_set) return;
  int i = (int)(intptr_t)ctx;                 // 0 = 12 h, 1 = 24 h
  ux_backend().setTime12h(i == 0);
  haptics.play(UxHaptic::Tick);
  refresh(g_set);
}

static void tz_step(void* ctx) {
  if (!g_set) return;
  int dir = (int)(intptr_t)ctx;               // -1 / +1 (30-minute steps)
  int tz = ux_backend().tzOffsetMin() + dir * 30;
  ux_backend().setTzOffsetMin(tz);            // clamps inside the backend
  haptics.play(UxHaptic::Tick);
  refresh(g_set);
}

static void timeout_action(void* ctx) {
  if (!g_set) return;
  int i = (int)(intptr_t)ctx;
  ux_backend().setScreenTimeoutMs(TIMEOUT_CHOICES[i]);
  haptics.play(UxHaptic::Tick);
  refresh(g_set);
}

static void settime_action(void*) {
  // Sets the RTC from the backend's "time source" — in this build that is the
  // serial time-set (send "T<epoch>" over USB) or the rtc_setter sketch. The
  // page explains this; a full on-device time entry UI comes with the OS phase.
  ux_toast("Use Serial 'T<epoch>' or rtc_setter", UX_TOAST_INFO);
}

// ── About page (restored) ─────────────────────────────────────────────────────
lv_obj_t* ux_about_page() {
  lv_obj_t* page = ux_nav_new_page();
  lv_obj_t* scroll = ux_plain(page, 0, UX_TITLE_H, UX_W, UX_H - UX_TITLE_H);
  ux_make_scroll_y(scroll);
  lv_obj_add_flag(scroll, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_flex_flow(scroll, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_flex_align(scroll, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_top(scroll, 8, 0);
  lv_obj_set_style_pad_bottom(scroll, 80, 0);
  lv_obj_set_style_pad_row(scroll, 10, 0);

  // (the old version used lv_obj_align inside a flex column, which LVGL
  //  ignores — the icon and title simply stacked with no gap)
  lv_obj_t* hi = ux_icon(scroll, UX_I_SHIELD, UX_ICON_L, ux_pal.accent);
  char vb[48];
  snprintf(vb, sizeof(vb), "SecureVault  %s", ux_backend().fwVersion());
  lv_obj_t* t = ux_label(scroll, vb, UX_F_BODY_B, ux_pal.text);
  lv_obj_set_width(t, ROW_W);
  lv_obj_set_style_text_align(t, LV_TEXT_ALIGN_CENTER, 0);
  lv_label_set_long_mode(t, LV_LABEL_LONG_DOT);
  (void)hi;

  char b[64];
  auto row = [&](const char* k, const char* v) {
    lv_obj_t* card = row_card(scroll, ROW_H);
    lv_obj_t* l = ux_label(card, k, UX_F_SMALL, ux_pal.text3);
    lv_obj_set_flex_grow(l, 1);
    lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    lv_obj_t* val = ux_label(card, v, UX_F_SMALL, ux_pal.text);
    lv_obj_set_style_text_align(val, LV_TEXT_ALIGN_RIGHT, 0);
  };
  snprintf(b, sizeof(b), "%d", ux_backend().entryCountAll());
  row("Entries", b);
  row("Capacity", "256 (SD)");
  row("Crypto", "AES-256-GCM");
  row("KDF", "PBKDF2-SHA256");
  row("Board", "AMOLED 2.06");
  row("Display", "410x502");
  if (ux_backend().lastPowerOff()[0]) row("Last power-off", ux_backend().lastPowerOff());

  ux_titlebar(page, "About");
  return page;
}

static void about_action(void*) {
  ux_nav_push(ux_about_page());
}

// ── Change PIN dialog (keypad reuses the lock screen styles) ──────────────────
// Two-step: old PIN, then new PIN (twice). Lives on lv_layer_top(), modal.
struct ChgPin {
  lv_obj_t* box;                                  // the dialog card
  lv_obj_t* prompt;
  lv_obj_t* dots;                                 // filled dots = typed length
  int step;                                       // 0 old, 1 new, 2 confirm new
  char old_[9], new_[9];
  int oldLen, newLen, newLen2;
};
static ChgPin* g_chg = nullptr;

static void chgpin_close(bool success) {
  if (!g_chg) return;
  ChgPin* c = g_chg;
  g_chg = nullptr;
  lv_obj_t* shade = (lv_obj_t*)lv_obj_get_user_data(c->box);
  if (shade) lv_obj_delete(shade);
  lv_obj_delete(c->box);
  // wipe the PINs from memory (same discipline as the lock screen)
  memset(c->old_, 0, sizeof(c->old_));
  memset(c->new_, 0, sizeof(c->new_));
  delete c;
  if (success) ux_toast("PIN changed", UX_TOAST_OK);
}

static const char* CHGPIN_PROMPTS[3] = {"Enter current PIN", "Enter new PIN (4-8 digits)", "Confirm new PIN"};

static void chgpin_draw_dots(ChgPin* c) {
  int len = c->step == 0 ? c->oldLen : c->step == 1 ? c->newLen : c->newLen2;
  int slots = len < 4 ? 4 : len;
  for (int i = 0; i < 8; i++) {
    lv_obj_t* d = lv_obj_get_child(c->dots, i);
    if (i >= slots) { lv_obj_add_flag(d, LV_OBJ_FLAG_HIDDEN); continue; }
    lv_obj_remove_flag(d, LV_OBJ_FLAG_HIDDEN);
    bool on = i < len;
    lv_obj_set_style_bg_opa(d, on ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_color(d, on ? ux_pal.accent : ux_pal.text3, 0);
    lv_obj_set_style_bg_color(d, ux_pal.accent, 0);
  }
  lv_label_set_text(c->prompt, CHGPIN_PROMPTS[c->step]);
}

static void chgpin_digit(void* ctx) {
  ChgPin* c = g_chg;
  if (!c) return;
  int d = (int)(intptr_t)ctx;
  char* buf = c->step == 0 ? c->old_ : c->step == 1 ? c->new_ : c->new_;
  int& len  = c->step == 0 ? c->oldLen : c->step == 1 ? c->newLen : c->newLen2;
  if (len >= 8) return;
  buf[len++] = (char)('0' + d);
  buf[len] = 0;
  haptics.play(UxHaptic::Tick);
  chgpin_draw_dots(c);
}

static void chgpin_advance(ChgPin* c);

static void chgpin_ok(void*) {
  ChgPin* c = g_chg;
  if (!c) return;
  chgpin_advance(c);
}

static void chgpin_back(void*) {
  ChgPin* c = g_chg;
  if (!c) return;
  char* buf = c->step == 0 ? c->old_ : c->step == 1 ? c->new_ : c->new_;
  int* len  = c->step == 0 ? &c->oldLen : c->step == 1 ? &c->newLen : &c->newLen2;
  if (*len > 0) { (*len)--; buf[*len] = 0; }
  haptics.play(UxHaptic::Tick);
  chgpin_draw_dots(c);
}

static void chgpin_advance(ChgPin* c) {
  if (c->step == 0) {
    if (c->oldLen < 4) { ux_toast("Current PIN too short", UX_TOAST_ERROR); return; }
    c->step = 1;
  } else if (c->step == 1) {
    if (c->newLen < 4 || c->newLen > 8) { ux_toast("New PIN must be 4-8 digits", UX_TOAST_ERROR); return; }
    c->step = 2;
  } else {
    if (c->newLen2 != c->newLen) { ux_toast("PINs do not match", UX_TOAST_ERROR); c->step = 1; c->newLen2 = 0; }
    else {
      if (ux_backend().changePin(c->old_, c->new_)) {
        haptics.play(UxHaptic::Ok);
        chgpin_close(true);
        return;
      }
      ux_toast("Current PIN wrong", UX_TOAST_ERROR);
      c->step = 0; c->oldLen = 0; c->newLen = 0; c->newLen2 = 0;
    }
  }
  c->old_[c->oldLen] = 0;
  chgpin_draw_dots(c);
}

static void chgpin_cancel(void*) { chgpin_close(false); }

static void chgpin_key(lv_obj_t* parent, const char* label, int x, int y, int w,
                       UxTapFn fn, intptr_t ctx, bool accent = false) {
  lv_obj_t* k = ux_card(parent, w, 44);
  lv_obj_set_pos(k, x, y);
  lv_obj_t* l = ux_label(k, label, UX_F_SMALL, accent ? ux_pal.on_accent : ux_pal.text);
  lv_obj_center(l);
  if (accent) lv_obj_set_style_bg_color(k, ux_pal.accent, 0);
  ux_tappable(k, fn, (void*)ctx);
}

static void chgpin_open() {
  if (g_chg) return;                            // already open
  ChgPin* c = new ChgPin();
  memset(c, 0, sizeof(*c));
  g_chg = c;

  // dim backdrop: click = cancel
  lv_obj_t* shade = lv_obj_create(lv_layer_top());
  lv_obj_remove_style_all(shade);
  lv_obj_set_size(shade, UX_W, UX_H);
  lv_obj_set_pos(shade, 0, 0);
  lv_obj_set_style_bg_color(shade, lv_color_black(), 0);
  lv_obj_set_style_bg_opa(shade, LV_OPA_COVER, 0);   // opaque: Settings must not show through the keypad
  lv_obj_add_flag(shade, LV_OBJ_FLAG_CLICKABLE);
  ux_tappable(shade, chgpin_cancel, nullptr);

  lv_obj_t* box = lv_obj_create(lv_layer_top());
  lv_obj_remove_style_all(box);
  lv_obj_set_size(box, UX_W, UX_H);              // the "card" is the full keypad layer
  lv_obj_set_pos(box, 0, 0);
  lv_obj_remove_flag(box, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_style_bg_opa(box, LV_OPA_TRANSP, 0);
  c->box = box;
  lv_obj_set_user_data(box, shade);              // delete shade with the box

  c->prompt = ux_label(box, CHGPIN_PROMPTS[0], UX_F_SMALL, ux_pal.text2);
  lv_obj_set_size(c->prompt, UX_W, 24);
  lv_obj_set_style_text_align(c->prompt, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_set_pos(c->prompt, 0, 96);

  c->dots = ux_plain(box, 0, 128, UX_W, 20);
  lv_obj_set_flex_flow(c->dots, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(c->dots, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(c->dots, 12, 0);
  for (int i = 0; i < 8; i++) {
    lv_obj_t* d = lv_obj_create(c->dots);
    lv_obj_remove_style_all(d);
    lv_obj_set_size(d, 14, 14);
    lv_obj_set_style_radius(d, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(d, 2, 0);
    lv_obj_remove_flag(d, LV_OBJ_FLAG_CLICKABLE);
  }

  // keypad: 3 rows x 3 cols of digits + bottom row [<- back] [0] [OK]
  const int KW = 96, KH = 52, GAPX = 14, GAPY = 12;
  const int GRID_W = 3 * KW + 2 * GAPX;
  const int X0 = (UX_W - GRID_W) / 2;
  const int Y0 = 170;
  for (int r = 0; r < 3; r++)
    for (int col = 0; col < 3; col++) {
      int digit = 1 + r * 3 + col;               // 1..9
      { const char dl[2] = {(char)('0' + digit), 0};
        chgpin_key(box, dl,
                   X0 + col * (KW + GAPX), Y0 + r * (KH + GAPY), KW, chgpin_digit, digit); }
    }
  chgpin_key(box, "<-", X0, Y0 + 3 * (KH + GAPY), KW, chgpin_back, 0);
  chgpin_key(box, "0", X0 + KW + GAPX, Y0 + 3 * (KH + GAPY), KW, chgpin_digit, 0);
  chgpin_key(box, "OK", X0 + 2 * (KW + GAPX), Y0 + 3 * (KH + GAPY), KW, chgpin_ok, 0, true);

  // title
  lv_obj_t* ttl = ux_label(box, "Change PIN", UX_F_BODY_B, ux_pal.text);
  lv_obj_set_size(ttl, UX_W, 28);
  lv_obj_set_style_text_align(ttl, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_set_pos(ttl, 0, 60);

  chgpin_draw_dots(c);
}

static void chgpin_action(void*) { chgpin_open(); }

void ux_vault_overlays_close() { chgpin_close(false); ux_confirm_dismiss(); }

// ── Factory reset (restored, with confirmation) ───────────────────────────────
static void factory_confirm() {
  ux_backend().factoryReset();
  haptics.play(UxHaptic::Lock);
  ux_vault_lock();                               // back to the (now empty) vault lock screen
  ux_toast("Vault erased", UX_TOAST_ERROR);
}

static void factory_action(void*) {
  // Confirmation dialog: red pill button. The old firmware wiped on a single
  // tap; on a touch watch that is one accidental tap from disaster, so this
  // build asks first.
  ux_confirm("Erase the vault and all secrets?", "This cannot be undone", factory_confirm);
}

static void display_action(void*) { ux_nav_push(ux_display_settings_page()); }

// ── page ─────────────────────────────────────────────────────────────────────
static void page_delete_cb(lv_event_t* e) {
  SetUI* u = (SetUI*)lv_event_get_user_data(e);
  // Unlink from the chain; pages can be deleted in any order (lock, app exit).
  if (g_set == u) g_set = u->below;
  else for (SetUI* p = g_set; p; p = p->below) if (p->below == u) { p->below = u->below; break; }
  delete u;
}

static void add_appearance(SetUI* u) {
  // ── Appearance ──
  section_label(u->scroll, "APPEARANCE");
  u->themeVal = setting_row(u->scroll, "Theme", "Air-Gapped");
  chiprow(u->scroll, THEME_NAMES, 4, u->themeChips, theme_action, 2);
}

static void add_security(SetUI* u) {
  // ── Security ──
  section_label(u->scroll, "SECURITY");
  u->lockVal = setting_row(u->scroll, "Auto-lock", "1 min");
  chiprow(u->scroll, LOCK_NAMES, 6, u->lockChips, lock_action, 3);
  action_row(u->scroll, "Change PIN", "4-8 digits \xC2\xB7 re-encrypts", chgpin_action);
}

static void add_display(SetUI* u) {
  // ── Display ──
  section_label(u->scroll, "DISPLAY");
  u->brightVal = setting_row(u->scroll, "Brightness", "69%");
  u->brightSlider = slider_row(u->scroll);
  lv_slider_set_range(u->brightSlider, 8, 255);
  lv_obj_add_event_cb(u->brightSlider, bright_cb, LV_EVENT_VALUE_CHANGED, nullptr);
  u->timeoutVal = setting_row(u->scroll, "Screen dim", "15 s");
  chiprow(u->scroll, TIMEOUT_NAMES, 5, u->timeoutChips, timeout_action, 3);

  // ── Clock ──
  section_label(u->scroll, "CLOCK");
  setting_row(u->scroll, "Hour format", "24-hour");
  static const char* const CLOCK_NAMES[2] = {"12-hour", "24-hour"};
  chiprow(u->scroll, CLOCK_NAMES, 2, u->clockChips, clock_action, 2);
  section_label(u->scroll, "TIME ZONE (30-MINUTE STEPS)");
  stepper_row(u->scroll, &u->tzVal, tz_step);

  // ── Feedback ──
  section_label(u->scroll, "FEEDBACK");
  u->hapticsChip = switch_row(u->scroll, "Vibration", haptics_action);
#if defined(OS_ENABLED) && OS_ENABLED
  lv_obj_t* note = ux_label(u->scroll, "Alarms and timers always vibrate", UX_F_CAPTION, ux_pal.text3);
  lv_obj_set_width(note, UX_W - 40);
#endif
}

static SetUI* settings_shell(lv_obj_t** pageOut) {
  SetUI* u = new SetUI();
  u->below = g_set;
  g_set = u;
  u->page = ux_nav_new_page();
  lv_obj_t* page = u->page;

  u->scroll = ux_plain(page, 0, UX_TITLE_H, UX_W, UX_H - UX_TITLE_H);
  ux_make_scroll_y(u->scroll);
  lv_obj_add_flag(u->scroll, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_flex_flow(u->scroll, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_flex_align(u->scroll, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_top(u->scroll, 0, 0);
  lv_obj_set_style_pad_bottom(u->scroll, 90, 0);
  lv_obj_set_style_pad_row(u->scroll, 10, 0);          // real gaps between rows (was 0: everything touched)

  *pageOut = page;
  return u;
}

static lv_obj_t* settings_finish(SetUI* u, const char* title) {
  ux_titlebar(u->page, title);
  refresh(u);
  lv_obj_add_event_cb(u->page, page_delete_cb, LV_EVENT_DELETE, u);
  return u->page;
}

lv_obj_t* ux_display_settings_page() {
  lv_obj_t* page;
  SetUI* u = settings_shell(&page);
  add_appearance(u);
  add_display(u);
  section_label(u->scroll, "DEVICE");
  action_row(u->scroll, "Set time", "USB Serial: T<unix-epoch>", settime_action);
  return settings_finish(u, "Display");
}

lv_obj_t* ux_settings_page() {
#if defined(OS_ENABLED) && OS_ENABLED
  if (!ux_list_alive()) return ux_display_settings_page();   // vault controls need an unlocked vault (e.g. the Setup app)
#endif
  lv_obj_t* page;
  SetUI* u = settings_shell(&page);
#if defined(OS_ENABLED) && OS_ENABLED
  add_security(u);                                // vault things only; display settings are their own page
  section_label(u->scroll, "DEVICE");
  action_row(u->scroll, "Display", "Theme, brightness, clock", display_action);
#else
  add_appearance(u);                              // vault-only build: one combined page, as in v6.7
  add_security(u);
  add_display(u);
  section_label(u->scroll, "DEVICE");
  action_row(u->scroll, "Set time", "USB Serial: T<unix-epoch>", settime_action);
#endif
  action_row(u->scroll, "About SecureVault", ux_backend().fwVersion(), about_action);
  {
    // Factory reset: red-tinted card, same geometry as every other action row
    lv_obj_t* card = action_row(u->scroll, "Factory reset", "Erase the vault \xC2\xB7 asks first", factory_action);
    lv_obj_set_style_bg_color(card, ux_pal.danger, 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_20, 0);
    lv_obj_t* col = lv_obj_get_child(card, 0);          // the title/hint column
    for (uint32_t i = 0; col && i < lv_obj_get_child_count(col); i++)
      lv_obj_set_style_text_color(lv_obj_get_child(col, i), ux_pal.danger, 0);
  }

#if defined(OS_ENABLED) && OS_ENABLED
  return settings_finish(u, "Settings");
#else
  return settings_finish(u, "Settings");
#endif
}
