// Shared chrome helpers for the shell and every app.
#include "os/shell.h"
#include "ux_widgets.h"
#include "ux_nav.h"

lv_color_t os_accent(int slot) {
  static const uint32_t C[6] = {0x4C8DFF, 0x34C38F, 0xF5A623, 0xE5578A, 0x9B7BFF, 0x2CC4D8};
  return lv_color_hex(C[((slot % 6) + 6) % 6]);
}
lv_color_t os_text_on(lv_color_t bg) {
  int lum = (bg.red * 299 + bg.green * 587 + bg.blue * 114) / 1000;      // perceived luminance 0..255
  return lum > 140 ? lv_color_black() : lv_color_white();
}
const char* os_link_text(OsLinkState s) {
  switch (s) { case OsLinkState::Off: return "Link off"; case OsLinkState::Advertising: return "Waiting for board";
               case OsLinkState::Syncing: return "Syncing"; case OsLinkState::Idle: return "Connected"; case OsLinkState::Uploading: return "Uploading"; }
  return "";
}
lv_obj_t* os_app_page(const char* title) {
  lv_obj_t* page = ux_nav_new_page();
  ux_titlebar(page, title);
  return page;
}
lv_obj_t* os_scroll_body(lv_obj_t* page) {
  lv_obj_t* b = ux_plain(page, 0, UX_TITLE_H, UX_W, UX_H - UX_TITLE_H);
  lv_obj_set_flex_flow(b, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_flex_align(b, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_row(b, 10, 0);
  lv_obj_set_style_pad_top(b, 6, 0);
  lv_obj_set_style_pad_bottom(b, 30, 0);
  ux_make_scroll_y(b);
  return b;
}
lv_obj_t* os_row(lv_obj_t* parent, const char* title, const char* sub, const char* icon, lv_color_t iconCol) {
  lv_obj_t* c = ux_card(parent, UX_W - 40, 72);
  lv_obj_set_height(c, LV_SIZE_CONTENT);
  lv_obj_set_style_min_height(c, 72, 0);
  lv_obj_set_flex_flow(c, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(c, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_hor(c, 16, 0); lv_obj_set_style_pad_ver(c, 10, 0); lv_obj_set_style_pad_column(c, 14, 0);
  if (icon) ux_icon(c, icon, UX_ICON_M, iconCol);
  lv_obj_t* col = ux_plain(c, 0, 0, 10, 10);
  lv_obj_set_size(col, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
  lv_obj_set_flex_grow(col, 1);
  lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_row(col, 3, 0);
  lv_obj_t* t = ux_label(col, title, UX_F_BODY_B, ux_pal.text);
  lv_obj_set_width(t, LV_PCT(100)); lv_label_set_long_mode(t, LV_LABEL_LONG_DOT);
  if (sub && sub[0]) { lv_obj_t* s = ux_label(col, sub, UX_F_CAPTION, ux_pal.text3); lv_obj_set_width(s, LV_PCT(100)); lv_label_set_long_mode(s, LV_LABEL_LONG_DOT); }
  return c;
}
lv_obj_t* os_pill_button(lv_obj_t* parent, const char* text, int w, UxTapFn fn, void* ctx, bool danger) {
  lv_obj_t* b = ux_card(parent, w, 56);
  lv_obj_set_style_radius(b, 28, 0);
  lv_obj_set_style_bg_color(b, danger ? ux_pal.danger : ux_pal.accent, 0);
  lv_obj_t* l = ux_label(b, text, UX_F_BODY_B, os_text_on(danger ? ux_pal.danger : ux_pal.accent));
  lv_obj_center(l);
  ux_tappable(b, fn, ctx);
  return b;
}
