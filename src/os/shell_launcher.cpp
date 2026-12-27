// Launcher: two-column grid of app tiles, built from the registry.
#include "os/shell.h"
#include "os/os_apphost.h"
#include "os/os_security.h"
#include "ux_widgets.h"
#include "ux_nav.h"
#include "os/os_hardware.h"

static void tile_tap(void* ctx) {
  if (ux_nav_busy()) return;                      // a launch during a page slide would leave an app with no page
  int idx = (int)(intptr_t)ctx;
  if (!OsAppHost::launch(idx)) { ux_toast("Cannot open app", UX_TOAST_ERROR); os_haptic(OsHaptic::Error); }
}

lv_obj_t* os_launcher_page() {
  lv_obj_t* page = os_app_page("Apps");
  lv_obj_t* body = os_scroll_body(page);
  const bool narrow = OsAppHost::count() > 6;     // three columns from the seventh app on
  const int tileW = narrow ? 118 : 172;
  if (OsAppHost::count() <= 9) {                  // 3 rows fit: no scrolling, so an upward swipe is always Home
    lv_obj_set_style_pad_bottom(body, 0, 0);
    lv_obj_remove_flag(body, LV_OBJ_FLAG_SCROLLABLE);
  }
  lv_obj_t* grid = ux_plain(body, 0, 0, UX_W, 10);
  lv_obj_set_size(grid, UX_W - 28, LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(grid, LV_FLEX_FLOW_ROW_WRAP);
  lv_obj_set_flex_align(grid, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
  lv_obj_set_style_pad_row(grid, 14, 0); lv_obj_set_style_pad_column(grid, 14, 0);
  for (int i = 0; i < OsAppHost::count(); i++) {
    const OsAppInfo& in = OsAppHost::app(i)->info();
    lv_obj_t* t = ux_card(grid, tileW, 132);
    lv_obj_set_style_radius(t, 26, 0);
    lv_obj_t* badge = ux_plain(t, 0, 0, 60, 60);
    lv_obj_set_style_radius(badge, LV_RADIUS_CIRCLE, 0); lv_obj_set_style_bg_opa(badge, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(badge, os_accent(in.accent), 0);
    lv_obj_align(badge, LV_ALIGN_TOP_MID, 0, 18);
    lv_obj_t* ic = ux_icon(badge, in.icon, UX_ICON_M, lv_color_white()); lv_obj_center(ic);
    lv_obj_t* nm = ux_label(t, in.name, UX_F_SMALL, ux_pal.text);
    lv_obj_set_width(nm, tileW - 12); lv_obj_set_style_text_align(nm, LV_TEXT_ALIGN_CENTER, 0); lv_label_set_long_mode(nm, LV_LABEL_LONG_DOT);
    lv_obj_align(nm, LV_ALIGN_BOTTOM_MID, 0, -14);
    ux_tappable(t, tile_tap, (void*)(intptr_t)i);
  }
  return page;
}
