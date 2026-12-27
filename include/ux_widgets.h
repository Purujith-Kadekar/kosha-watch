#pragma once
// Reusable building blocks for the LVGL UI.
#include "ux_theme.h"
#include "ux_icons.h"
#include "ux_backend.h"

// ── basics ───────────────────────────────────────────────────────────────────
lv_obj_t* ux_page_new(lv_obj_t* parent);                       // full-screen black page (no scroll, no padding)
lv_obj_t* ux_label(lv_obj_t* parent, const char* txt, const lv_font_t* f, lv_color_t c);
lv_obj_t* ux_icon(lv_obj_t* parent, const char* glyph, const lv_font_t* f, lv_color_t c);
lv_obj_t* ux_plain(lv_obj_t* parent, int x, int y, int w, int h);   // transparent, non-scrolling container
void      ux_make_scroll_y(lv_obj_t* o);                       // vertical kinetic scroll, no scrollbar, elastic

// ── tap vs scroll ────────────────────────────────────────────────────────────
// A press on a scrollable list only becomes an action if the finger stayed put:
// moved less than UX_TAP_SLACK_PX and did not scroll any ancestor. This is what
// stops "scroll the list" from "opening the entry under the finger".
typedef void (*UxTapFn)(void* ctx);
#define UX_TAP_SLACK_PX 14
void ux_tappable(lv_obj_t* obj, UxTapFn fn, void* ctx);   // action fires on clean tap only

// ── marquee: text that does not fit scrolls (circular, with a pause) like Android ──
//   box width is fixed; text shorter than the box is shown static (centered or left)
lv_obj_t* ux_marquee(lv_obj_t* parent, int w, const lv_font_t* f, lv_color_t c, bool center, lv_color_t fadeColor);
void      ux_marquee_set(lv_obj_t* m, const char* text);
void      ux_marquee_set_color(lv_obj_t* m, lv_color_t c);

// ── soft edge fade (opaque -> transparent) ───────────────────────────────────
enum UxFadeDir { UX_FADE_TOP = 0, UX_FADE_BOTTOM = 1, UX_FADE_LEFT = 2, UX_FADE_RIGHT = 3 };
lv_obj_t* ux_fade(lv_obj_t* parent, int x, int y, int w, int h, UxFadeDir dir, lv_color_t color);

// ── title bar: battery (left), marquee title (centre), clock (right) ─────────
lv_obj_t* ux_titlebar(lv_obj_t* page, const char* title);       // returns the bar; title is a marquee
void      ux_titlebar_set(lv_obj_t* bar, const char* title);
#define UX_TITLE_H 60

// refreshes every title bar (call once per second; the app does this)
void ux_status_refresh();
// Forces every clock on screen (title bars, lock clock, panel, AOD) to redraw
// NOW — called when the user flips 12/24-hour or the time zone.
void ux_status_refresh_all();

// ── toast: short message at the bottom ────────────────────────────────────────
enum UxToastKind { UX_TOAST_INFO = 0, UX_TOAST_OK = 1, UX_TOAST_ERROR = 2 };
void ux_toast(const char* text, UxToastKind kind = UX_TOAST_INFO);

// Modal confirmation dialog (dangerous actions): dark shade + card with the
// question, a red CONFIRM pill and a grey Cancel pill. `onYes` fires only on
// the CONFIRM pill. Tap the shade = cancel.
void ux_confirm(const char* title, const char* subtitle, void (*onYes)(), const char* yesText = "ERASE EVERYTHING");
void ux_confirm_dismiss();   // close it without running onYes

// ── pressable card/button helpers ────────────────────────────────────────────
lv_obj_t* ux_card(lv_obj_t* parent, int w, int h);             // clickable rounded surface with press feedback

void ux_scroll_touch_feed(int x, int y, bool down, uint32_t t_ms);   // raw touch stream -> momentum velocity
bool ux_scroll_touch_stopped_glide();                                // this touch caught a gliding list (not a tap)

void ux_show_power_off(const char* caption);          // full-screen "Powering off", rendered immediately
void ux_hide_power_off();                                  // remove the power-off overlay (standby wake)
void ux_busy_show(const char* glyph, const char* text);    // full-screen "Starting ..." card, rendered immediately
void ux_busy_hide();
