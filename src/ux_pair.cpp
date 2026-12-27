#include "ux_screens.h"
#include "ux_widgets.h"
#include "haptic_manager.h"
#include <stdio.h>

// Full-screen Bluetooth pairing prompt (on the top layer, above every page and the lock screen).
static lv_obj_t* s_pair = nullptr;
static void (*s_onCancel)() = nullptr;
static void (*s_onConfirm)() = nullptr;

static void cancel_action(void*) {
  haptics.play(UxHaptic::Back);
  if (s_onCancel) s_onCancel();
  // We are inside the Cancel button's own event: deleting its parent now would free it under LVGL's feet.
  if (s_pair) { lv_obj_add_flag(s_pair, LV_OBJ_FLAG_HIDDEN); lv_obj_delete_async(s_pair); s_pair = nullptr; }
}

static void confirm_action(void* btn) {
  haptics.play(UxHaptic::Ok);
  if (s_onConfirm) { s_onConfirm(); s_onConfirm = nullptr; }
  lv_obj_add_flag((lv_obj_t*)btn, LV_OBJ_FLAG_HIDDEN);     // once is enough; the screen closes when pairing ends
}

void ux_pair_hide() {
  if (s_pair) { lv_obj_delete(s_pair); s_pair = nullptr; }
}

void ux_pair_show(uint32_t code, void (*onCancel)(), void (*onConfirm)()) {
  ux_pair_hide();
  s_onCancel = onCancel;
  s_onConfirm = onConfirm;

  lv_obj_t* p = lv_obj_create(lv_layer_top());
  lv_obj_remove_style_all(p);
  lv_obj_set_size(p, UX_W, UX_H);
  lv_obj_set_style_bg_color(p, ux_pal.bg, 0);
  lv_obj_set_style_bg_opa(p, LV_OPA_COVER, 0);
  lv_obj_remove_flag(p, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_flag(p, LV_OBJ_FLAG_CLICKABLE);          // swallow touches so nothing underneath reacts
  s_pair = p;

  lv_obj_t* ic = ux_icon(p, UX_I_BLUETOOTH, UX_ICON_L, ux_pal.accent);
  lv_obj_align(ic, LV_ALIGN_TOP_MID, 0, 70);
  lv_obj_t* t = ux_label(p, "Pair with a device", UX_F_HEAD, ux_pal.text);
  lv_obj_align(t, LV_ALIGN_TOP_MID, 0, 138);

  char b[16];
  if (code) snprintf(b, sizeof(b), "%03u %03u", (unsigned)(code / 1000), (unsigned)(code % 1000));
  else snprintf(b, sizeof(b), "---");
  lv_obj_t* c = ux_label(p, b, UX_F_BIG, ux_pal.accent);
  lv_obj_align(c, LV_ALIGN_TOP_MID, 0, 196);
  lv_obj_t* h = ux_label(p, "Check this code on the other device", UX_F_CAPTION, ux_pal.text3);
  lv_obj_align(h, LV_ALIGN_TOP_MID, 0, 262);

  lv_obj_t* btn = lv_obj_create(p);
  lv_obj_remove_style_all(btn);
  lv_obj_add_style(btn, &ux_st_key, 0);
  lv_obj_add_style(btn, &ux_st_key_pr, LV_STATE_PRESSED);
  lv_obj_set_size(btn, 200, 60);
  lv_obj_align(btn, LV_ALIGN_TOP_MID, 0, onConfirm ? 392 : 330);
  lv_obj_set_style_transform_pivot_x(btn, 100, 0);
  lv_obj_set_style_transform_pivot_y(btn, 30, 0);
  lv_obj_remove_flag(btn, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_flag(btn, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_t* l = ux_label(btn, "Cancel", UX_F_BODY_B, ux_pal.text);
  lv_obj_center(l);
  ux_tappable(btn, cancel_action, nullptr);

  if (!onConfirm) return;
  lv_obj_t* yes = lv_obj_create(p);
  lv_obj_remove_style_all(yes);
  lv_obj_add_style(yes, &ux_st_key, 0);
  lv_obj_add_style(yes, &ux_st_key_pr, LV_STATE_PRESSED);
  lv_obj_set_style_bg_color(yes, ux_pal.accent, 0);
  lv_obj_set_size(yes, 200, 60);
  lv_obj_align(yes, LV_ALIGN_TOP_MID, 0, 310);
  lv_obj_remove_flag(yes, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_flag(yes, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_t* yl = ux_label(yes, "Pair", UX_F_BODY_B, ux_pal.bg);
  lv_obj_center(yl);
  ux_tappable(yes, confirm_action, yes);
}
