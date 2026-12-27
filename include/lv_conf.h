/**
 * lv_conf.h — LVGL 9.2 configuration for the SecureVault UI.
 * Used by the firmware (ESP32-S3) AND by the host test harness, so the UI
 * that is reviewed on screen shots is exactly the UI that runs on the watch.
 * Only the options that differ from LVGL's defaults are listed.
 */
#ifndef LV_CONF_H
#define LV_CONF_H

#define LV_COLOR_DEPTH 16

/* CO5300 wants BIG-ENDIAN RGB565 on the QSPI wire. With this flag LVGL's own
 * renderer produces that byte order directly (lv_draw_sw_rgb565_swap runs as
 * part of the flush path in lv_refr.c), so the panel flush hands the draw
 * buffer to DMA untouched — no per-pixel swap, no staging copy. The host
 * harness un-swaps in its own flush, so screenshots stay identical. */
#define LV_COLOR_16_SWAP 1

/* memory: on the watch every LVGL allocation goes to PSRAM (src/ux_lvmem.cpp). The C library's malloc keeps
 * anything up to 512 B in internal RAM, which UI objects then fill and fragment. */
#ifdef ESP_PLATFORM
#define LV_USE_STDLIB_MALLOC    LV_STDLIB_CUSTOM
#else
#define LV_USE_STDLIB_MALLOC    LV_STDLIB_CLIB
#endif
#define LV_USE_STDLIB_STRING    LV_STDLIB_CLIB
#define LV_USE_STDLIB_SPRINTF   LV_STDLIB_CLIB

/* we run LVGL from our own task / harness loop */
#define LV_USE_OS               LV_OS_NONE

/* refresh / input timing */
#define LV_DEF_REFR_PERIOD      16
#define LV_INDEV_DEF_READ_PERIOD 10
#define LV_DPI_DEF              315

/* software renderer: RGB565 display + ARGB8888 for layers (opacity/transform) */
#define LV_DRAW_SW_SUPPORT_RGB565       1
/* REQUIRED for scaled/rotated RGB565 images (the Wi-Fi QR page upscales a
 * 41x41 canvas): lv_draw_sw_img converts transformed RGB565 to RGB565A8 and
 * lv_draw_sw_transform silently no-ops without this flag (it then blends
 * uninitialized memory -> garbage stripes; verified on the host harness). */
#define LV_DRAW_SW_SUPPORT_RGB565A8     1
#define LV_DRAW_SW_SUPPORT_RGB888       0
#define LV_DRAW_SW_SUPPORT_XRGB8888     0
#define LV_DRAW_SW_SUPPORT_ARGB8888     1
#define LV_DRAW_SW_SUPPORT_L8           0
#define LV_DRAW_SW_SUPPORT_AL88         0
#define LV_DRAW_SW_SUPPORT_A8           1
#define LV_DRAW_SW_SUPPORT_I1           0
#define LV_DRAW_LAYER_SIMPLE_BUF_SIZE   (48 * 1024)
#define LV_DRAW_SW_SHADOW_CACHE_SIZE    0
#define LV_DRAW_SW_COMPLEX              1

/* logging: warnings and errors only */
#define LV_USE_LOG              1
#define LV_LOG_LEVEL            LV_LOG_LEVEL_WARN
#define LV_LOG_PRINTF           0

#define LV_USE_ASSERT_NULL          1
#define LV_USE_ASSERT_MALLOC        1
#define LV_USE_ASSERT_STYLE         0
#define LV_USE_ASSERT_MEM_INTEGRITY 0
#define LV_USE_ASSERT_OBJ           0

/* fonts: our own Inter + icon fonts are compiled in (ux_font_*.c).
 * Montserrat 14 stays enabled because LVGL needs a default font. */
#define LV_FONT_MONTSERRAT_14   1
#define LV_FONT_DEFAULT         &lv_font_montserrat_14
#define LV_USE_FONT_COMPRESSED  0
#define LV_USE_FONT_PLACEHOLDER 1

/* text */
#define LV_TXT_ENC              LV_TXT_ENC_UTF8

/* widgets we use */
#define LV_USE_ARC          1
#define LV_USE_BAR          1
#define LV_USE_BUTTON       1
#define LV_USE_IMAGE        1
#define LV_USE_LABEL        1
#define LV_USE_LINE         1
#define LV_USE_SLIDER       1
#define LV_USE_SWITCH       1
#define LV_USE_SPINNER      1
#define LV_USE_TEXTAREA     1
#define LV_USE_QRCODE       1
/* widgets we do not use */
#define LV_USE_ANIMIMG      0
#define LV_USE_CALENDAR     0
#define LV_USE_CANVAS       1
#define LV_USE_CHART        0
#define LV_USE_CHECKBOX     0
#define LV_USE_DROPDOWN     0
#define LV_USE_IMAGEBUTTON  0
#define LV_USE_KEYBOARD     0
#define LV_USE_LED          0
#define LV_USE_LIST         0
#define LV_USE_MENU         0
#define LV_USE_MSGBOX       0
#define LV_USE_ROLLER       1
#define LV_USE_SCALE        0
#define LV_USE_SPAN         0
#define LV_USE_SPINBOX      0
#define LV_USE_TABLE        0
#define LV_USE_TABVIEW      0
#define LV_USE_TILEVIEW     0
#define LV_USE_WIN          0

#define LV_USE_FLEX         1
#define LV_USE_GRID         0

/* no demos, examples, system monitor, profiler */
#ifdef UX_PERF_HUD            // build with -DUX_PERF_HUD=1 for a live FPS/CPU overlay
#define LV_USE_SYSMON       1
#define LV_USE_PERF_MONITOR 1
#define LV_USE_PERF_MONITOR_POS LV_ALIGN_BOTTOM_MID
#else
#define LV_USE_SYSMON       0
#define LV_USE_PERF_MONITOR 0
#endif
#define LV_USE_MEM_MONITOR  0
#define LV_USE_PROFILER     0
#define LV_BUILD_EXAMPLES   0
#define LV_USE_DEMO_WIDGETS 0

#endif /* LV_CONF_H */
