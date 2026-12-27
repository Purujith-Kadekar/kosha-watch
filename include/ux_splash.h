#pragma once
// ux_splash.h — boot animation (brand mark + wordmark). Lives on lv_layer_sys() so the OS can build its
// screens underneath; it fades into whatever is there.

#ifndef UX_BRAND_NAME
#define UX_BRAND_NAME    "KOSHA"                  // ASCII, up to 10 letters
#endif
#ifndef UX_BRAND_TAGLINE
#define UX_BRAND_TAGLINE "OFFLINE  \xC2\xB7  PRIVATE"
#endif

void ux_splash_show();        // call with LVGL up, before anything else is drawn (LVGL lock or no LVGL task yet)
void ux_splash_wait_intro();  // blocks until the intro has played; call WITHOUT the LVGL lock
void ux_splash_finish();      // hold, fade into the screen below, delete itself (LVGL lock held)
