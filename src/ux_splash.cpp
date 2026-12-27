#include "ux_splash.h"
#include <string.h>
#include <lvgl.h>
#ifdef ARDUINO
#include <Arduino.h>
#endif

LV_FONT_DECLARE(inter_48b);
LV_FONT_DECLARE(inter_20);

namespace {
const uint32_t INTRO_MS = 1700;   // everything has arrived
const uint32_t HOLD_MS  = 2300;   // earliest start of the fade-out
const uint32_t FADE_MS  = 450;
lv_obj_t* s_root  = nullptr;
uint32_t  s_start = 0;

void a_opa(void* o, int32_t v)   { lv_obj_set_style_opa((lv_obj_t*)o, (lv_opa_t)v, 0); }
void a_rise(void* o, int32_t v)  { lv_obj_set_style_translate_y((lv_obj_t*)o, v, 0); }
void a_sweep(void* o, int32_t v) { lv_arc_set_angles((lv_obj_t*)o, 0, v); }
void a_width(void* o, int32_t v) { lv_obj_set_width((lv_obj_t*)o, v); }

void run(void* obj, lv_anim_exec_xcb_t fn, int32_t from, int32_t to, uint32_t ms, uint32_t delay) {
  lv_anim_t a;
  lv_anim_init(&a);
  lv_anim_set_var(&a, obj);
  lv_anim_set_exec_cb(&a, fn);
  lv_anim_set_values(&a, from, to);
  lv_anim_set_duration(&a, ms);
  lv_anim_set_delay(&a, delay);
  lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
  lv_anim_start(&a);
}

lv_obj_t* box(lv_obj_t* parent, int w, int h, uint32_t color, lv_opa_t opa) {
  lv_obj_t* o = lv_obj_create(parent);
  lv_obj_remove_style_all(o);
  lv_obj_set_size(o, w, h);
  lv_obj_set_style_bg_color(o, lv_color_hex(color), 0);
  lv_obj_set_style_bg_opa(o, opa, 0);
  lv_obj_clear_flag(o, LV_OBJ_FLAG_SCROLLABLE);
  return o;
}

lv_obj_t* text(lv_obj_t* parent, const char* s, const lv_font_t* f, uint32_t color) {
  lv_obj_t* l = lv_label_create(parent);
  lv_label_set_text(l, s);
  lv_obj_set_style_text_font(l, f, 0);
  lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
  return l;
}
}  // namespace

void ux_splash_show() {
  if (s_root) return;
  // The default LVGL screen is white: black it, so nothing bright can show before or after the splash.
  lv_obj_set_style_bg_color(lv_screen_active(), lv_color_black(), 0);
  lv_obj_set_style_bg_opa(lv_screen_active(), LV_OPA_COVER, 0);

  s_root = box(lv_layer_sys(), LV_PCT(100), LV_PCT(100), 0x000000, LV_OPA_COVER);
  lv_obj_add_flag(s_root, LV_OBJ_FLAG_CLICKABLE);      // swallows touches while it is up

  // Mark: a ring drawn clockwise from the top around a single point.
  lv_obj_t* ring = lv_arc_create(s_root);
  lv_obj_remove_style_all(ring);
  lv_obj_set_size(ring, 104, 104);
  lv_obj_align(ring, LV_ALIGN_CENTER, 0, -84);
  lv_obj_clear_flag(ring, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_style_arc_width(ring, 4, LV_PART_INDICATOR);
  lv_obj_set_style_arc_color(ring, lv_color_hex(0xE8C27A), LV_PART_INDICATOR);
  lv_obj_set_style_arc_opa(ring, LV_OPA_COVER, LV_PART_INDICATOR);
  lv_obj_set_style_arc_rounded(ring, true, LV_PART_INDICATOR);
  lv_arc_set_rotation(ring, 270);
  lv_arc_set_angles(ring, 0, 0);
  run(ring, a_sweep, 0, 360, 900, 100);

  lv_obj_t* dot = box(s_root, 18, 18, 0xE8C27A, LV_OPA_COVER);
  lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
  lv_obj_align(dot, LV_ALIGN_CENTER, 0, -84);
  lv_obj_set_style_opa(dot, LV_OPA_TRANSP, 0);
  run(dot, a_opa, 0, 255, 350, 750);

  // Wordmark: one label per letter so they can arrive one after another.
  lv_obj_t* row = box(s_root, LV_SIZE_CONTENT, 76, 0x000000, LV_OPA_TRANSP);
  lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
  lv_obj_set_style_pad_column(row, 14, 0);
  lv_obj_align(row, LV_ALIGN_CENTER, 0, 30);
  const char* name = UX_BRAND_NAME;
  for (size_t i = 0; i < strlen(name) && i < 10; i++) {
    const char c[2] = { name[i], 0 };
    lv_obj_t* l = text(row, c, &inter_48b, 0xFFFFFF);
    lv_obj_set_style_opa(l, LV_OPA_TRANSP, 0);
    run(l, a_opa, 0, 255, 420, 500 + i * 90);
    run(l, a_rise, 22, 0, 420, 500 + i * 90);
  }

  lv_obj_t* line = box(s_root, 0, 2, 0xE8C27A, LV_OPA_COVER);
  lv_obj_align(line, LV_ALIGN_CENTER, 0, 76);
  run(line, a_width, 0, 120, 450, 1100);

  lv_obj_t* tag = text(s_root, UX_BRAND_TAGLINE, &inter_20, 0x8A8A8E);
  lv_obj_set_style_text_letter_space(tag, 3, 0);
  lv_obj_align(tag, LV_ALIGN_CENTER, 0, 112);
  lv_obj_set_style_opa(tag, LV_OPA_TRANSP, 0);
  run(tag, a_opa, 0, 255, 400, 1300);

  s_start = lv_tick_get();
}

void ux_splash_wait_intro() {
#ifdef ARDUINO
  while (s_root && lv_tick_get() - s_start < INTRO_MS) delay(10);
#endif
}

void ux_splash_finish() {
  if (!s_root) return;
  const uint32_t shown = lv_tick_get() - s_start;
  const uint32_t wait  = shown < HOLD_MS ? HOLD_MS - shown : 0;
  run(s_root, a_opa, 255, 0, FADE_MS, wait);
  lv_obj_delete_delayed(s_root, wait + FADE_MS + 20);
  s_root = nullptr;
}
