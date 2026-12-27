#pragma once
// os_chrome.h — shared status chrome, and ownership of lv_layer_top().  UI task only.
//
// Time, battery and Bluetooth come from the title bar (ux_titlebar). The board-link dot (top centre, every page of the
// foreground app): green = connected, accent = syncing/uploading, grey = waiting for the board, ring = link off.
//
// Anything on the top layer is treated as belonging to the foreground app unless it is marked "system".
#include "lvgl.h"

#define OS_OVERLAY_SYSTEM LV_OBJ_FLAG_USER_1

void os_chrome_update();                          // cheap; redraws only when something changed
lv_obj_t* os_chrome_link_dot();                   // test hook; nullptr before first use

void os_overlay_mark_system(lv_obj_t* o);         // this overlay survives app teardown
void os_overlay_mark_system_top();                // ... the newest top-layer object
void os_overlays_baseline();                      // mark everything currently there
void os_overlays_dismiss_app();                   // cancel dialogs, hide toasts / leftovers
