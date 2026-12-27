#include "ux_theme.h"
#include "ux_backend.h"
#include <stdio.h>
#include <string.h>

UxPalette ux_pal;
lv_style_t ux_st_page, ux_st_card, ux_st_card_pr, ux_st_chip, ux_st_chip_on,
           ux_st_key, ux_st_key_pr, ux_st_pill, ux_st_pill_pr, ux_st_transparent;

// Rounded-glass safe area. Override with build flags, e.g.  -DUX_SAFE_X=56 -DUX_CORNER_R=72
// v5.5: defaults raised — the real glass cuts deeper than the first portrait
// build assumed (status icons sat under the arc). Corner radius 64, safe
// inset 52. Settings > Screen edge can still tune both at run time.
#ifndef UX_SAFE_X
#define UX_SAFE_X 52
#endif
#ifndef UX_CORNER_R
#define UX_CORNER_R 64
#endif
static int s_safeX = UX_SAFE_X;
static int s_cornerR = UX_CORNER_R;
static bool s_styles_ready = false;
static lv_style_transition_dsc_t s_tr;
// PERF: only the background colour transitions on press. The old list also
// animated TRANSFORM_SCALE — in LVGL 9 ANY object whose scale != 256 is drawn
// through a temporary ARGB8888 layer (a 378x80 list row = ~120 KB, allocated
// in PSRAM, cleared, rendered, transformed, blended — every frame of the
// press). That made every tap/press visibly lag. Colour-only feedback costs
// one cheap rounded-rect repaint.
static const lv_style_prop_t s_tr_props[] = {
  LV_STYLE_BG_COLOR, LV_STYLE_PROP_INV
};

int  ux_safe_x()   { return s_safeX; }
int  ux_corner_r() { return s_cornerR; }
void ux_set_safe(int safeX, int cornerR) {
  if (safeX < 0) safeX = 0;     if (safeX > 120) safeX = 120;
  if (cornerR < 0) cornerR = 0; if (cornerR > 120) cornerR = 120;
  s_safeX = safeX; s_cornerR = cornerR;
}

static void set_palette(uint8_t id) {
  ux_pal.bg       = lv_color_hex(0x000000);
  ux_pal.surface  = lv_color_hex(0x131316);
  ux_pal.surface2 = lv_color_hex(0x202026);
  ux_pal.line     = lv_color_hex(0x2A2A31);
  ux_pal.text     = lv_color_hex(0xF2F2F7);
  ux_pal.text2    = lv_color_hex(0x9C9CA6);
  ux_pal.text3    = lv_color_hex(0x666670);
  ux_pal.danger   = lv_color_hex(0xFF5A52);
  ux_pal.warn     = lv_color_hex(0xFFB938);
  ux_pal.ok       = lv_color_hex(0x34D26B);
  switch (id) {
    case 1:  // Monochrome
      ux_pal.accent = lv_color_hex(0xE8E8ED); ux_pal.accent_dim = lv_color_hex(0x3A3A40); ux_pal.on_accent = lv_color_hex(0x000000); break;
    case 2:  // Emerald
      ux_pal.accent = lv_color_hex(0x2FD77B); ux_pal.accent_dim = lv_color_hex(0x0F4A2C); ux_pal.on_accent = lv_color_hex(0x00140A); break;
    case 3:  // Sunlight (restored from the old firmware): light surfaces,
             // near-black text — the outdoor-readable one. Same hues as
             // Air-Gapped but darkened for contrast on light grey.
      ux_pal.bg       = lv_color_hex(0xE8E8EC);
      ux_pal.surface  = lv_color_hex(0xF4F4F7);
      ux_pal.surface2 = lv_color_hex(0xFFFFFF);
      ux_pal.line     = lv_color_hex(0xC9C9D2);
      ux_pal.text     = lv_color_hex(0x17171C);
      ux_pal.text2    = lv_color_hex(0x4A4A55);
      ux_pal.text3    = lv_color_hex(0x8A8A96);
      ux_pal.danger   = lv_color_hex(0xB3261E);
      ux_pal.warn     = lv_color_hex(0x8A5A00);
      ux_pal.ok       = lv_color_hex(0x14672F);
      ux_pal.accent     = lv_color_hex(0x0B57D0);
      ux_pal.accent_dim = lv_color_hex(0xB3D1F7);
      ux_pal.on_accent  = lv_color_hex(0xFFFFFF);
      break;
    default: // 0 = Air-Gapped
      ux_pal.accent = lv_color_hex(0x3B9EFF); ux_pal.accent_dim = lv_color_hex(0x143A66); ux_pal.on_accent = lv_color_hex(0x00101F); break;
  }
}

static void build_styles() {
  if (s_styles_ready) {
    lv_style_reset(&ux_st_page);   lv_style_reset(&ux_st_card);  lv_style_reset(&ux_st_card_pr);
    lv_style_reset(&ux_st_chip);   lv_style_reset(&ux_st_chip_on);
    lv_style_reset(&ux_st_key);    lv_style_reset(&ux_st_key_pr);
    lv_style_reset(&ux_st_pill);   lv_style_reset(&ux_st_pill_pr); lv_style_reset(&ux_st_transparent);
  }
  s_styles_ready = true;

  lv_style_transition_dsc_init(&s_tr, s_tr_props, lv_anim_path_ease_out, 60, 0, NULL);

  lv_style_init(&ux_st_page);
  lv_style_set_bg_color(&ux_st_page, ux_pal.bg);
  lv_style_set_bg_opa(&ux_st_page, LV_OPA_COVER);
  lv_style_set_border_width(&ux_st_page, 0);
  lv_style_set_radius(&ux_st_page, 0);
  lv_style_set_pad_all(&ux_st_page, 0);
  lv_style_set_text_color(&ux_st_page, ux_pal.text);
  lv_style_set_text_font(&ux_st_page, UX_F_BODY);

  lv_style_init(&ux_st_transparent);
  lv_style_set_bg_opa(&ux_st_transparent, LV_OPA_TRANSP);
  lv_style_set_border_width(&ux_st_transparent, 0);
  lv_style_set_pad_all(&ux_st_transparent, 0);
  lv_style_set_radius(&ux_st_transparent, 0);

  lv_style_init(&ux_st_card);
  lv_style_set_bg_color(&ux_st_card, ux_pal.surface);
  lv_style_set_bg_opa(&ux_st_card, LV_OPA_COVER);
  lv_style_set_radius(&ux_st_card, 22);
  lv_style_set_border_width(&ux_st_card, 0);
  lv_style_set_pad_all(&ux_st_card, 0);
  lv_style_set_transition(&ux_st_card, &s_tr);

  lv_style_init(&ux_st_card_pr);
  lv_style_set_bg_color(&ux_st_card_pr, ux_pal.surface2);

  lv_style_init(&ux_st_chip);
  lv_style_set_bg_color(&ux_st_chip, ux_pal.surface);
  lv_style_set_bg_opa(&ux_st_chip, LV_OPA_COVER);
  lv_style_set_radius(&ux_st_chip, LV_RADIUS_CIRCLE);
  lv_style_set_border_width(&ux_st_chip, 0);
  lv_style_set_pad_hor(&ux_st_chip, 18);
  lv_style_set_pad_ver(&ux_st_chip, 7);
  lv_style_set_text_color(&ux_st_chip, ux_pal.text2);
  lv_style_set_text_font(&ux_st_chip, UX_F_SMALL);
  lv_style_set_transition(&ux_st_chip, &s_tr);

  lv_style_init(&ux_st_chip_on);
  lv_style_set_bg_color(&ux_st_chip_on, ux_pal.accent);
  lv_style_set_text_color(&ux_st_chip_on, ux_pal.on_accent);

  lv_style_init(&ux_st_key);
  lv_style_set_bg_color(&ux_st_key, ux_pal.surface);
  lv_style_set_bg_opa(&ux_st_key, LV_OPA_COVER);
  lv_style_set_radius(&ux_st_key, 24);
  lv_style_set_border_width(&ux_st_key, 0);
  lv_style_set_pad_all(&ux_st_key, 0);
  lv_style_set_text_color(&ux_st_key, ux_pal.text);
  lv_style_set_text_font(&ux_st_key, UX_F_KEYPAD);
  lv_style_set_transition(&ux_st_key, &s_tr);

  lv_style_init(&ux_st_key_pr);
  lv_style_set_bg_color(&ux_st_key_pr, ux_pal.accent_dim);

  lv_style_init(&ux_st_pill);
  lv_style_set_bg_color(&ux_st_pill, ux_pal.accent);
  lv_style_set_bg_opa(&ux_st_pill, LV_OPA_COVER);
  lv_style_set_radius(&ux_st_pill, LV_RADIUS_CIRCLE);
  lv_style_set_border_width(&ux_st_pill, 0);
  lv_style_set_pad_all(&ux_st_pill, 0);
  lv_style_set_text_color(&ux_st_pill, ux_pal.on_accent);
  lv_style_set_text_font(&ux_st_pill, UX_F_BODY_B);
  lv_style_set_transition(&ux_st_pill, &s_tr);

  lv_style_init(&ux_st_pill_pr);
  lv_style_set_bg_color(&ux_st_pill_pr, ux_pal.accent_dim);
  lv_style_set_text_color(&ux_st_pill_pr, ux_pal.text);
}

void ux_theme_init(uint8_t themeId) { set_palette(themeId); build_styles(); }

// v5.7 "themes are not responsive": MANY objects got their colours set
// DIRECTLY (ux_label(…, ux_pal.text) -> lv_obj_set_style_text_color local
// style). Those colours are frozen into each object's local style — neither
// report_style_change nor invalidate re-reads them, so half the UI kept the
// old palette after a theme switch. Fix: snapshot the palette before the
// switch, then walk EVERY object on EVERY layer and remap any local-style
// colour that matches an old entry to the new one.
static void remap_obj_colors(lv_obj_t* root, const UxPalette& oldPal) {
  auto remap = [&](lv_color_t c) -> lv_color_t {
    const lv_color_t* olds[] = { &oldPal.bg, &oldPal.surface, &oldPal.surface2, &oldPal.line,
                                 &oldPal.text, &oldPal.text2, &oldPal.text3, &oldPal.accent,
                                 &oldPal.accent_dim, &oldPal.on_accent, &oldPal.danger,
                                 &oldPal.warn, &oldPal.ok };
    const lv_color_t* news[] = { &ux_pal.bg, &ux_pal.surface, &ux_pal.surface2, &ux_pal.line,
                                 &ux_pal.text, &ux_pal.text2, &ux_pal.text3, &ux_pal.accent,
                                 &ux_pal.accent_dim, &ux_pal.on_accent, &ux_pal.danger,
                                 &ux_pal.warn, &ux_pal.ok };
    for (int i = 0; i < 13; i++)
      if (lv_color_eq(c, *olds[i])) return *news[i];
    return c;                                   // not a palette colour: leave it
  };
  uint32_t n = lv_obj_get_child_count(root);
  for (uint32_t i = 0; i < n; i++) remap_obj_colors(lv_obj_get_child(root, i), oldPal);
  // remap this object's own local style colours (lv_obj_set_style_* writes a
  // LOCAL style; shared-style objects are already covered by report_style_change)
  lv_style_value_t v;
  lv_color_t c;
  if (lv_obj_get_local_style_prop(root, LV_STYLE_TEXT_COLOR, &v, 0) == LV_STYLE_RES_FOUND) {
    c = remap(v.color);
    if (!lv_color_eq(c, v.color)) lv_obj_set_style_text_color(root, c, 0);
  }
  if (lv_obj_get_local_style_prop(root, LV_STYLE_BG_COLOR, &v, 0) == LV_STYLE_RES_FOUND) {
    c = remap(v.color);
    if (!lv_color_eq(c, v.color)) lv_obj_set_style_bg_color(root, c, 0);
  }
}

void ux_theme_set(uint8_t themeId) {
  UxPalette oldPal = ux_pal;                    // snapshot for the remap below
  set_palette(themeId);
  build_styles();
  // lv_style_reset + re-fill does NOT notify the objects that use the style,
  // so an already-built screen kept painting the OLD palette (found by the
  // harness: Sunlight half-applied). Report the change so every object
  // re-reads its (shared) styles and repaints.
  lv_obj_report_style_change(NULL);
  // …and re-point every DIRECTLY-coloured object at the new palette.
  remap_obj_colors(lv_screen_active(), oldPal);
  remap_obj_colors(lv_layer_top(), oldPal);
  remap_obj_colors(lv_layer_sys(), oldPal);
  lv_obj_invalidate(lv_screen_active());
  lv_obj_invalidate(lv_layer_top());
}

// ── clock formatting ─────────────────────────────────────────────────────────
void ux_format_time(char* out, size_t n, int hour24, int minute, char* sub, size_t subN) {
  if (sub && subN) sub[0] = 0;
  if (!out || n < 6) { if (out && n) out[0] = 0; return; }
  bool t12 = ux_backend().time12h();
  if (t12) {
    int h = hour24 % 12; if (h == 0) h = 12;           // 0 -> 12, 13 -> 1
    const char* ap = hour24 < 12 ? "AM" : "PM";
    snprintf(out, n, "%d:%02d", h, minute);
    if (sub && subN >= 3) { sub[0] = ap[0]; sub[1] = ap[1]; sub[2] = 0; }
    else { strncat(out, " ", n - strlen(out) - 1); strncat(out, ap, n - strlen(out) - 1); }
  } else {
    snprintf(out, n, "%02d:%02d", hour24, minute);
  }
}

lv_color_t ux_color_for(const char* name) {
  static const uint32_t PAL[8] = {0xFF8A65, 0xFFC247, 0x7ED58F, 0x4FD1C5, 0x5FA8FF, 0xA594FF, 0xFF7EB6, 0xC4CCD6};
  uint32_t h = 2166136261u;
  for (const char* p = name; p && *p; p++) { h ^= (uint8_t)*p; h *= 16777619u; }
  return lv_color_hex(PAL[(h >> 8) % 8]);
}
