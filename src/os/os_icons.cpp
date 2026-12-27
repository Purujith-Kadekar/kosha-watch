#include "os/os_icons.h"
#include <string.h>

static lv_image_dsc_t g_dsc[48];
static int g_n = -1;
static void build() {
  g_n = 0;
  for (const OsIconRaw* r = os_icon_table; r->name && g_n < 48; r++, g_n++) {
    lv_image_dsc_t& d = g_dsc[g_n]; memset(&d, 0, sizeof d);
    d.header.magic = LV_IMAGE_HEADER_MAGIC; d.header.cf = LV_COLOR_FORMAT_A8;
    d.header.w = (uint16_t)r->size; d.header.h = (uint16_t)r->size; d.header.stride = (uint16_t)r->size;
    d.data_size = (uint32_t)(r->size * r->size); d.data = r->data;
  }
}
bool os_icon_known(const char* name) { for (const OsIconRaw* r = os_icon_table; r->name; r++) if (!strcmp(r->name, name)) return true; return false; }
const lv_image_dsc_t* os_icon_dsc(const char* name, int want) {
  if (g_n < 0) build();
  int best = -1, bestd = 1 << 20, i = 0;
  for (const OsIconRaw* r = os_icon_table; r->name; r++, i++)
    if (!strcmp(r->name, name)) { int d = r->size > want ? r->size - want : want - r->size; if (d < bestd) { bestd = d; best = i; } }
  return best >= 0 ? &g_dsc[best] : nullptr;
}
lv_obj_t* os_icon_obj(lv_obj_t* parent, const char* name, int size, lv_color_t tint) {
  const lv_image_dsc_t* d = os_icon_dsc(name, size);
  lv_obj_t* im = lv_image_create(parent);
  if (d) lv_image_set_src(im, d);
  lv_obj_set_style_image_recolor(im, tint, 0); lv_obj_set_style_image_recolor_opa(im, LV_OPA_COVER, 0);
  lv_obj_remove_flag(im, LV_OBJ_FLAG_CLICKABLE);
  return im;
}
