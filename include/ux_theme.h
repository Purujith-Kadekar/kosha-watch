#pragma once
// ═══════════════════════════════════════════════════════════════════════════════
//  ux_theme.h — colours, type scale, geometry and shared styles for the new UI
//
//  Canvas: 410 x 502 logical pixels, PORTRAIT, native panel resolution (no
//  scaling, no rotation — the watch is worn portrait). The watch glass has
//  ROUNDED CORNERS, so nothing important may sit in the corner arcs.
//  ux_safe_x() is the minimum horizontal inset for content in the top and
//  bottom bands; both values are tunable at run time (Settings > Screen edge).
// ═══════════════════════════════════════════════════════════════════════════════
#include "lvgl.h"

#define UX_W 410   // portrait: panel width
#define UX_H 502   // portrait: panel height

LV_FONT_DECLARE(inter_20);
LV_FONT_DECLARE(inter_24);
LV_FONT_DECLARE(inter_28);
LV_FONT_DECLARE(inter_24b);
LV_FONT_DECLARE(inter_28b);
LV_FONT_DECLARE(inter_32b);
LV_FONT_DECLARE(inter_38b);
LV_FONT_DECLARE(inter_48b);
LV_FONT_DECLARE(inter_80b);
LV_FONT_DECLARE(ux_icons_20);
LV_FONT_DECLARE(ux_icons_28);
LV_FONT_DECLARE(ux_icons_38);

// type scale
#define UX_F_CAPTION   (&inter_20)    // labels, hints
#define UX_F_SMALL     (&inter_24)    // secondary text
#define UX_F_BODY      (&inter_28)    // values
#define UX_F_BODY_B    (&inter_28b)   // row titles, buttons
#define UX_F_TITLE     (&inter_28b)   // page titles
#define UX_F_HEAD      (&inter_32b)
#define UX_F_KEYPAD    (&inter_38b)
#define UX_F_BIG       (&inter_48b)
#define UX_F_CLOCK     (&inter_80b)   // digits + ":" "%" "." "AMP" only
#define UX_ICON_S      (&ux_icons_20)
#define UX_ICON_M      (&ux_icons_28)
#define UX_ICON_L      (&ux_icons_38)

struct UxPalette {
  lv_color_t bg;          // true black (AMOLED: pixels off)
  lv_color_t surface;     // cards, keys
  lv_color_t surface2;    // pressed / raised
  lv_color_t line;        // separators
  lv_color_t text;        // primary
  lv_color_t text2;       // secondary
  lv_color_t text3;       // tertiary / hints
  lv_color_t accent;
  lv_color_t accent_dim;  // pressed accent / tinted fills
  lv_color_t on_accent;   // text on accent
  lv_color_t danger;
  lv_color_t warn;
  lv_color_t ok;
};
extern UxPalette ux_pal;

// themeId: 0 = Air-Gapped, 1 = Monochrome, 2 = Emerald (same ids the vault stores in NVS)
void ux_theme_init(uint8_t themeId);
void ux_theme_set(uint8_t themeId);

// Rounded-corner safe area (pixels). Defaults suit a ~56 px corner radius.
int  ux_safe_x();
int  ux_corner_r();
void ux_set_safe(int safeX, int cornerR);

// shared styles (initialised by ux_theme_init)
extern lv_style_t ux_st_page;      // black full-screen page
extern lv_style_t ux_st_card;      // rounded surface
extern lv_style_t ux_st_card_pr;   // pressed state
extern lv_style_t ux_st_chip;
extern lv_style_t ux_st_chip_on;
extern lv_style_t ux_st_key;
extern lv_style_t ux_st_key_pr;
extern lv_style_t ux_st_pill;      // accent button
extern lv_style_t ux_st_pill_pr;
extern lv_style_t ux_st_transparent;

// colour helper: stable colour per name (avatars)
lv_color_t ux_color_for(const char* name);

// ── clock formatting (one source of truth for every clock on the device) ────
// Formats hour:minute per the user's 12/24-hour setting (ux_backend().time12h()).
//   out     "10:59" or "10:59 AM" (always NUL-terminated; need >= 16 bytes)
//   sub     if non-null, receives just the AM/PM suffix ("" in 24h mode)
// The AM/PM suffix is returned separately so callers can draw it in a smaller
// font (the big lock clock does that) while sharing the same digits string.
void ux_format_time(char* out, size_t n, int hour24, int minute, char* sub, size_t subN);
