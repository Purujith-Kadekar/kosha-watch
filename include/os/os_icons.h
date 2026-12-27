#pragma once
// os_icons.h — tiny A8 (alpha-only) icon set generated from the Figma geometry (tools/assets/gen_icons.py).
// Flash-resident, no decoder, no image cache. Tint with lv_obj_set_style_image_recolor().
#include "lvgl.h"
struct OsIconRaw { const char* name; int size; const uint8_t* data; };
extern const OsIconRaw os_icon_table[];
const lv_image_dsc_t* os_icon_dsc(const char* name, int wantSize);   // nearest available size, nullptr if unknown
lv_obj_t* os_icon_obj(lv_obj_t* parent, const char* name, int size, lv_color_t tint);   // image widget, already tinted
bool os_icon_known(const char* name);
