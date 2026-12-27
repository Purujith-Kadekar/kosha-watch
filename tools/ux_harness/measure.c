// Measure text widths in the UI fonts (host, LVGL) — drives titlebar geometry.
#include "lvgl.h"
LV_FONT_DECLARE(inter_20);
LV_FONT_DECLARE(inter_24);
#define UX_F_SMALL   (&inter_24)
#define UX_F_CAPTION (&inter_20)
#include <stdio.h>
#include <string.h>

int main() {
  lv_init();
  const char* strs[] = {"10:59", "9:41", "10:59 AM", "9:41 AM", "100%", "72%", "AM", "PM"};
  for (int f = 0; f < 2; f++) {
    const lv_font_t* font = f == 0 ? UX_F_SMALL : UX_F_CAPTION;
    printf("%s:\n", f == 0 ? "inter_24" : "inter_20");
    for (int i = 0; i < 8; i++)
      printf("  %-10s %d px\n", strs[i], (int)lv_text_get_width(strs[i], (uint32_t)strlen(strs[i]), font, 0));
  }
  return 0;
}
