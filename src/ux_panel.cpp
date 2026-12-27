#include "ux_screens.h"
#include "ux_widgets.h"
#include "ux_nav.h"
#include "ux_theme.h"
#include "haptic_manager.h"
#include <string.h>
#include <stdio.h>

// ═════════════════════════════════════════════════════════════════════════════
//  Control panel — swipe DOWN from the top edge (phone-style quick settings).
//
//  Lives on lv_layer_top() above every page, so it works from anywhere: the
//  vault, a detail page, even the lock screen. Drag it down / tap outside /
//  swipe up to close.
//
//  Contents:
//    row 1: Bluetooth toggle · Lock now · AOD toggle
//    row 2: brightness slider
//  Nothing vault-related lives here: Dashboard, AP mode and vault settings belong inside the Vault app.
// ═════════════════════════════════════════════════════════════════════════════

static lv_obj_t* s_panel = nullptr;                  // the sliding sheet
static lv_obj_t* s_btIcon = nullptr;
static lv_obj_t* s_btLbl = nullptr;
static lv_obj_t* s_aodIcon = nullptr;
static lv_obj_t* s_aodLbl = nullptr;
static lv_obj_t* s_brightSlider = nullptr;
static lv_obj_t* s_clock = nullptr;
static lv_obj_t* s_batt = nullptr;
static bool s_open = false;
static lv_timer_t* s_live = nullptr;                 // status refresh, runs only while the sheet is on screen
// Optional gate: a host may restrict where the panel opens (null = everywhere, which is what WatchOS wants).
static bool (*s_gate)() = nullptr;
void ux_panel_set_gate(bool (*allowed)()) { s_gate = allowed; }
static bool gate_ok() { return !s_gate || s_gate(); }

static const int PANEL_BASE_H = 288;
static int PANEL_H = PANEL_BASE_H;                   // grows while the optional extra row is visible
// One optional row below the brightness slider (the music player's now-playing control).
static void (*s_rowBuild)(lv_obj_t* box) = nullptr;
static bool (*s_rowRefresh)() = nullptr;             // returns false: hide the row
static int s_rowH = 0;
static lv_obj_t* s_row = nullptr;
static lv_obj_t* s_handle = nullptr;
static void ensure_row();                            // defined below
void ux_panel_set_row(int height, void (*build)(lv_obj_t*), bool (*refresh)()) { s_rowH = height; s_rowBuild = build; s_rowRefresh = refresh; ensure_row(); }
// v5.8: pull zone 28 -> 48 px. Same reason as the page-edge zones: a fast
// downward flick has already travelled 20-40 px by the first touch report, so
// a 28 px strip often never saw the press and the panel "needed a slow pull".
static const int GRAB_ZONE_H = 48;                   // top edge pull zone
#define CLOSED_Y (-PANEL_H)                          // fully hidden

// ── helpers ──────────────────────────────────────────────────────────────────
static void apply_row() {                            // size the sheet for what the extra row currently shows
  if (!s_row) return;
  bool show = s_rowRefresh && s_rowRefresh();
  int h = PANEL_BASE_H + (show ? s_rowH : 0);
  if (show) lv_obj_remove_flag(s_row, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(s_row, LV_OBJ_FLAG_HIDDEN);
  if (h == PANEL_H) return;
  bool closed = !s_open && lv_obj_get_y(s_panel) <= CLOSED_Y;
  PANEL_H = h;
  lv_obj_set_height(s_panel, PANEL_H);
  lv_obj_set_y(s_handle, PANEL_H - 18);
  if (closed) lv_obj_set_y(s_panel, CLOSED_Y);
}
static void set_panel_y(int y) {
  if (y < CLOSED_Y) y = CLOSED_Y;
  if (y > 0) y = 0;
  lv_obj_set_y(s_panel, y);
}

static void refresh_tiles() {
  UxBackend& be = ux_backend();
  bool bt = be.bleEnabled();
  // Three Bluetooth states, not two: Off / On / Paired. "Paired" (a phone or
  // PC is actually connected over HID) is what the user needs to see before
  // typing — the old tile showed "On" in that case, which read as wrong.
  if (be.bleBusy()) {
    lv_obj_set_style_text_color(s_btIcon, bt ? ux_pal.accent : ux_pal.text3, 0);
    lv_label_set_text(s_btLbl, bt ? "Bluetooth\nStarting" : "Bluetooth\nStopping");
  } else if (bt && be.bleConnected()) {
    lv_obj_set_style_text_color(s_btIcon, ux_pal.accent, 0);
    lv_label_set_text(s_btLbl, "Bluetooth\nPaired");
  } else if (bt) {
    lv_obj_set_style_text_color(s_btIcon, ux_pal.accent, 0);
    lv_label_set_text(s_btLbl, "Bluetooth\nOn");
  } else {
    lv_obj_set_style_text_color(s_btIcon, ux_pal.text3, 0);
    lv_label_set_text(s_btLbl, "Bluetooth\nOff");
  }
  bool aod = be.aodEnabled();
  lv_obj_set_style_text_color(s_aodIcon, aod ? ux_pal.accent : ux_pal.text3, 0);
  lv_label_set_text(s_aodLbl, aod ? "Always-on\nOn" : "Always-on\nOff");
  UxClock c = be.now();
  if (c.valid) {
    char tb[16];
    ux_format_time(tb, sizeof(tb), c.hour, c.minute, nullptr, 0);
    lv_label_set_text(s_clock, tb);
  }
  UxBattery b = be.battery();
  lv_label_set_text_fmt(s_batt, "%d%% %s", b.percent, b.charging ? "Charging" : (b.usb ? "USB" : "Battery"));
  apply_row();
}

// ── close / open with animation ──────────────────────────────────────────────
static void slide_exec(void*, int32_t v) { set_panel_y(v); }
void ux_panel_reset();
static void panel_set_visible(bool vis);               // fwd (defined after build_panel)
static bool s_liveArmed = false;

static void panel_close_done(lv_anim_t*) {
  panel_set_visible(false);
  if (s_live) lv_timer_pause(s_live);
}
// Also closes a sheet that is only partly pulled out (s_open still false): it must never be left hanging.
static void panel_close() {
  if (!s_open && lv_obj_get_y(s_panel) <= CLOSED_Y) return;
  if (s_open) haptics.play(UxHaptic::Back);
  s_open = false;
  lv_anim_t a; lv_anim_init(&a);
  lv_anim_set_var(&a, s_panel);
  lv_anim_set_exec_cb(&a, slide_exec);
  lv_anim_set_values(&a, lv_obj_get_y(s_panel), CLOSED_Y);
  lv_anim_set_duration(&a, 120);                       // v5.7: snappier shut (was 150)
  lv_anim_set_path_cb(&a, lv_anim_path_ease_in);
  lv_anim_set_completed_cb(&a, panel_close_done);
  lv_anim_start(&a);
}

// While open: keep clock / battery / Bluetooth state current, and drop the sheet if the screen slept
// meanwhile (LVGL timers stop with the panel dark, which shows up here as a long gap).
static void live_cb(lv_timer_t*) {
  static uint32_t last = 0;
  uint32_t now = lv_tick_get(), gap = now - last;
  last = now;
  if (s_liveArmed && gap > 3000) { ux_panel_reset(); return; }
  s_liveArmed = true;
  refresh_tiles();
}

static void panel_open() {
  if (!s_open) haptics.play(UxHaptic::Click);
  s_open = true;                                       // (also re-seats a sheet that was dragged part of the way)
  panel_set_visible(true);                           // backdrop (catches taps)
  refresh_tiles();
  // slider follows the CURRENT brightness (the panel is built once; the value
  // may have changed in Settings since — v5.7 "brightness resets" follow-up)
  lv_slider_set_value(s_brightSlider, ux_backend().brightness(), LV_ANIM_OFF);
  s_liveArmed = false;
  lv_timer_reset(s_live); lv_timer_resume(s_live);
  lv_anim_t a; lv_anim_init(&a);
  lv_anim_set_var(&a, s_panel);
  lv_anim_set_exec_cb(&a, slide_exec);
  lv_anim_set_values(&a, lv_obj_get_y(s_panel), 0);
  lv_anim_set_duration(&a, 150);                       // v5.7: reads instant at 60 fps (was 190)
  lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
  lv_anim_start(&a);
}

// ── tile actions ─────────────────────────────────────────────────────────────
static void bt_action(void*) {
  UxBackend& be = ux_backend();
  bool on = !be.bleEnabled();
  if (be.setBleEnabled(on)) {
    haptics.play(on ? UxHaptic::Ok : UxHaptic::Tick);
    ux_toast(on ? "Bluetooth on" : "Bluetooth off", UX_TOAST_OK);
  } else {
    haptics.play(UxHaptic::Error);
    ux_toast(be.mode() == UxMode::BLE ? "Could not switch Bluetooth" : "Switch to Bluetooth mode first", UX_TOAST_ERROR);
  }
  refresh_tiles();
}

static void aod_action(void*) {
  UxBackend& be = ux_backend();
  bool on = !be.aodEnabled();
  be.setAodEnabled(on);
  haptics.play(UxHaptic::Tick);
  ux_toast(on ? "Always-on display on" : "Always-on display off", UX_TOAST_INFO);
  refresh_tiles();
}

static void lock_action(void*) {
  panel_close();
  ux_app_lock();
  ux_backend().beep(UxBeep::Lock);
  haptics.play(UxHaptic::Lock);
}

// ── input: sheet drag + backdrop tap ─────────────────────────────────────────
// Drag tracking with a real velocity estimate, so a quick FLICK down opens
// (and a flick up shuts) instead of the sheet stopping wherever the finger
// lifted. The old code only looked at position (40 % rule); a fast short
// pull never crossed 40 % and the sheet snapped shut — that was the
// "jittery" feel. Now: past 40 % shown OR flicking > 0.35 px/ms -> open.
struct SheetDrag {
  bool dragging = false;
  int pressY = 0;
  uint32_t lastT = 0;
  int lastY = 0;
  float vel = 0;                                     // px/ms, screen-y sign
};
static SheetDrag s_drag;

static void drag_begin_y(int y, uint32_t t) {
  if (!s_open) apply_row();                          // right height before the sheet appears
  s_drag.dragging = true;
  s_drag.pressY = y; s_drag.lastY = y; s_drag.lastT = t; s_drag.vel = 0;
  lv_anim_delete(s_panel, slide_exec);               // stop any running slide
}
static void drag_update_y(int y, uint32_t t) {
  if (!s_drag.dragging) return;
  if (t != s_drag.lastT) {
    float v = (float)(y - s_drag.lastY) / (float)(int32_t)(t - s_drag.lastT);
    s_drag.vel = 0.5f * s_drag.vel + 0.5f * v;
    s_drag.lastY = y; s_drag.lastT = t;
  }
}
static void drag_begin(lv_event_t*) {
  lv_indev_t* indev = lv_indev_active();
  lv_point_t pt = {0, 0};
  if (indev) lv_indev_get_point(indev, &pt);
  drag_begin_y(pt.y, lv_tick_get());
}

static void drag_update(lv_event_t*) {
  lv_indev_t* indev = lv_indev_active();
  lv_point_t pt = {0, 0};
  if (indev) lv_indev_get_point(indev, &pt);
  drag_update_y(pt.y, lv_tick_get());
}

static void drag_end(bool openIfFlick) {
  if (!s_drag.dragging) return;
  s_drag.dragging = false;
  int y = lv_obj_get_y(s_panel);
  bool open = y > CLOSED_Y + PANEL_H * 35 / 100;      // past 35 % shown
  if (openIfFlick) {                                   // ...or flicking hard in that direction
    if (s_drag.vel > 0.30f) open = true;
    if (s_drag.vel < -0.30f) open = false;
  }
  if (open) panel_open(); else panel_close();
}

static void sheet_evt_cb(lv_event_t* e) {
  lv_event_code_t code = lv_event_get_code(e);

  if (code == LV_EVENT_PRESSED) { drag_begin(e); return; }
  if (code == LV_EVENT_PRESSING && s_drag.dragging) {
    drag_update(e);
    lv_point_t pt = {0, 0};
    lv_indev_t* indev = lv_indev_active();
    if (indev) lv_indev_get_point(indev, &pt);
    int dy = pt.y - s_drag.pressY;
    // dragging down pulls it open; dragging up pushes it away
    int y = s_open ? dy : CLOSED_Y + dy;
    set_panel_y(y);
    return;
  }
  if ((code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) && s_drag.dragging) {
    if (code == LV_EVENT_PRESS_LOST) { s_drag.dragging = false; panel_close(); return; }
    drag_end(true);
    return;
  }
}

// Backdrop covers everything below the sheet; tapping it closes.
static void backdrop_evt_cb(lv_event_t* e) {
  if (lv_event_get_code(e) != LV_EVENT_RELEASED) return;
  fprintf(stderr, "[panel] close via backdrop\n");
  panel_close();
}

// ── top-edge pull-down (v5.8: driven by the raw touch stream) ─────────────────
// Same reasoning as the page swipes: a 28 px strip object only fired when the
// first touch sample landed inside it. Now the START may be anywhere in the top
// PULL_BAND px, the sheet follows the finger from the first 5 px of downward
// travel, and horizontal-dominant movement is left to the page swipe.
static const int PULL_BAND = 64;
static const int PULL_GRAB = 5;
static bool s_pullCand = false, s_pullActive = false;
bool ux_panel_dragging() { return s_pullActive; }
void ux_panel_cancel_pull() { s_pullCand = false; s_pullActive = false; }   // a page swipe took this touch
void ux_panel_touch_feed(lv_indev_t* indev, int x, int y, bool down, uint32_t t) {
  static bool prev = false;
  static int x0 = 0, y0 = 0;
  if (!s_panel) { prev = down; return; }
  if (down && !prev) {
    x0 = x; y0 = y; s_pullActive = false;
    s_pullCand = !s_open && y0 <= PULL_BAND && gate_ok();
  } else if (down && prev && s_pullCand) {
    int dy = y - y0;
    int dx = x > x0 ? x - x0 : x0 - x;
    if (!s_pullActive) {
      if (dx > 20 && dx > dy * 3 / 2) s_pullCand = false;   // sideways: that is a page swipe
      else if (dy >= PULL_GRAB) {
        s_pullActive = true;
        drag_begin_y(y0, t);
        set_panel_y(CLOSED_Y);
        lv_indev_wait_release(indev);                  // the page under the finger must not also react
      }
    }
    if (s_pullActive) {
      drag_update_y(y, t);
      set_panel_y(CLOSED_Y + (dy > 0 ? dy : 0));
    }
  } else if (!down && prev) {
    if (s_pullActive) { s_pullActive = false; drag_end(true); }
    s_pullCand = false;
  }
  prev = down;
}

// ── brightness slider ────────────────────────────────────────────────────────
static void bright_cb(lv_event_t* e) {
  lv_obj_t* slider = (lv_obj_t*)lv_event_get_target(e);
  int v = lv_slider_get_value(slider);
  ux_backend().setBrightness(v);
}

// ═════════════════════════════════════════════════════════════════════════════
//  build (once) + public API
// ═════════════════════════════════════════════════════════════════════════════
static lv_obj_t* make_tile(lv_obj_t* parent, int x, int y, int w, int h,
                           const char* glyph, const char* text,
                           lv_obj_t** iconOut, lv_obj_t** lblOut, UxTapFn fn) {
  lv_obj_t* card = ux_card(parent, w, h);
  lv_obj_set_pos(card, x, y);
  // Column layout instead of hand-placed offsets: icon on top, label under it,
  // both centred, with real padding — nothing can touch the card edge.
  lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_flex_align(card, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_all(card, 8, 0);
  lv_obj_set_style_pad_row(card, 8, 0);
  lv_obj_t* ic = ux_icon(card, glyph, UX_ICON_M, ux_pal.accent);
  lv_obj_t* l = ux_label(card, text, UX_F_CAPTION, ux_pal.text2);
  lv_obj_set_width(l, w - 8);                          // whole card width: "Bluetooth" no longer ellipsised
  lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
  lv_label_set_long_mode(l, LV_LABEL_LONG_CLIP);
  if (iconOut) *iconOut = ic;
  if (lblOut) *lblOut = l;
  if (fn) ux_tappable(card, fn, nullptr);
  return card;
}

static void build_panel() {
  if (s_panel) return;

  // backdrop (below the sheet, above pages): tap to dismiss
  lv_obj_t* backdrop = lv_obj_create(lv_layer_top());
  lv_obj_remove_style_all(backdrop);
  lv_obj_set_size(backdrop, UX_W, UX_H);
  lv_obj_set_pos(backdrop, 0, 0);
  lv_obj_set_style_bg_color(backdrop, lv_color_black(), 0);
  // PERF: transparent. A 40 % black scrim over the whole screen has to be
  // alpha-blended (and the page under it repainted) on EVERY frame of the
  // slide. The sheet itself is opaque, so the scrim added cost, not clarity.
  // The backdrop stays clickable: tapping outside the sheet still closes it.
  lv_obj_set_style_bg_opa(backdrop, LV_OPA_TRANSP, 0);
  lv_obj_add_flag(backdrop, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(backdrop, backdrop_evt_cb, LV_EVENT_ALL, nullptr);
  lv_obj_add_flag(backdrop, LV_OBJ_FLAG_HIDDEN);
  // the sheet
  s_panel = lv_obj_create(lv_layer_top());
  lv_obj_remove_style_all(s_panel);
  lv_obj_set_size(s_panel, UX_W, PANEL_H);
  lv_obj_set_pos(s_panel, 0, CLOSED_Y);
  lv_obj_set_style_bg_color(s_panel, ux_pal.surface, 0);
  lv_obj_set_style_bg_opa(s_panel, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(s_panel, 30, 0);
  lv_obj_set_style_border_width(s_panel, 0, 0);
  lv_obj_remove_flag(s_panel, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_flag(s_panel, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(s_panel, sheet_evt_cb, LV_EVENT_ALL, nullptr);
  lv_obj_set_user_data(s_panel, backdrop);           // backdrop tied to the sheet

  // grabber handle
  lv_obj_t* handle = s_handle = ux_plain(s_panel, (UX_W - 56) / 2, PANEL_H - 18, 56, 5);    // at the edge you swipe up from
  lv_obj_set_style_radius(handle, 3, 0);
  lv_obj_set_style_bg_color(handle, ux_pal.line, 0);
  lv_obj_set_style_bg_opa(handle, LV_OPA_COVER, 0);

  // status line: clock + battery
  s_clock = ux_label(s_panel, "--:--", UX_F_BODY_B, ux_pal.text);
  lv_obj_set_pos(s_clock, 22, 26);
  s_batt = ux_label(s_panel, "", UX_F_CAPTION, ux_pal.text2);
  lv_obj_align(s_batt, LV_ALIGN_TOP_RIGHT, -22, 30);

  // row 1: three tiles, 108 x 104, 10 px gaps (3*108 + 2*10 = 344 -> 33 px side margin)
  const int TILE_W = 108, TILE_H = 104, TGAP = 10;
  const int ROW1 = 62;
  const int x0 = (UX_W - 3 * TILE_W - 2 * TGAP) / 2;
  make_tile(s_panel, x0, ROW1, TILE_W, TILE_H, UX_I_BLUETOOTH, "Bluetooth\nOff", &s_btIcon, &s_btLbl, bt_action);
  make_tile(s_panel, x0 + TILE_W + TGAP, ROW1, TILE_W, TILE_H, UX_I_LOCK, "Lock\nnow", nullptr, nullptr, lock_action);
  make_tile(s_panel, x0 + 2 * (TILE_W + TGAP), ROW1, TILE_W, TILE_H, UX_I_EYE, "Always-on\nOff", &s_aodIcon, &s_aodLbl, aod_action);

  // row 2: brightness (label, then a slider with a big, easy-to-grab knob)
  const int SX = 28, SW = UX_W - 2 * SX;
  lv_obj_t* blab = ux_label(s_panel, "Brightness", UX_F_CAPTION, ux_pal.text3);
  lv_obj_set_pos(blab, SX, 180);
  s_brightSlider = lv_slider_create(s_panel);
  lv_obj_set_size(s_brightSlider, SW, 14);
  lv_obj_set_pos(s_brightSlider, SX, 214);
  lv_obj_set_style_pad_all(s_brightSlider, 8, LV_PART_KNOB);   // knob ~30 px: a real touch target
  lv_slider_set_range(s_brightSlider, 8, 255);
  lv_slider_set_value(s_brightSlider, ux_backend().brightness(), LV_ANIM_OFF);
  lv_obj_add_event_cb(s_brightSlider, bright_cb, LV_EVENT_VALUE_CHANGED, nullptr);


  ensure_row();

  s_live = lv_timer_create(live_cb, 500, nullptr);
  lv_timer_pause(s_live);
}

static void panel_set_visible(bool vis) {
  lv_obj_t* backdrop = (lv_obj_t*)lv_obj_get_user_data(s_panel);
  if (vis) lv_obj_remove_flag(backdrop, LV_OBJ_FLAG_HIDDEN);
  else     lv_obj_add_flag(backdrop, LV_OBJ_FLAG_HIDDEN);
}

static void ensure_row() {                           // below the slider, above the grabber
  if (!s_panel || s_row || !s_rowBuild) return;
  s_row = ux_plain(s_panel, 0, PANEL_BASE_H - 30, UX_W, s_rowH);
  lv_obj_add_flag(s_row, LV_OBJ_FLAG_HIDDEN);
  s_rowBuild(s_row);
}

// intercept the open animation so the backdrop fades in
static void panel_open_with_backdrop() {
  if (!s_panel) build_panel();
  panel_open();                                      // shows the backdrop itself
}

// ── public API ───────────────────────────────────────────────────────────────
void ux_panel_init() {
  build_panel();
}

void ux_panel_open()  { if (!gate_ok()) return; panel_open_with_backdrop(); }
void ux_panel_close() { panel_close(); }
bool ux_panel_is_open() { return s_open; }

// Called when the page underneath is replaced (lock, Home) so the sheet never stays stranded: snaps shut at once.
void ux_panel_reset() {
  if (!s_panel) return;
  ux_panel_cancel_pull();
  s_drag.dragging = false;
  s_open = false;
  lv_anim_delete(s_panel, slide_exec);
  set_panel_y(CLOSED_Y);
  panel_close_done(nullptr);
}

// Repaint the panel's clock with the current 12/24-hour setting (called when
// the user flips the clock mode; harmless when the panel is closed).
void ux_panel_refresh_clock() {
  if (s_clock) refresh_tiles();
}
