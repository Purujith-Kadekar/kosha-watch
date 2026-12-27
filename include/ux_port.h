#pragma once
// ════════════════════════════════════════════════════════════════════════════════
//  ux_port.h — LVGL <-> Waveshare 2.06" AMOLED (CO5300, QSPI) + FT3168 touch
//
//  PORTRAIT: LVGL renders a 410 x 502 canvas that matches the panel 1:1 (no
//  rotation, no transpose) — the watch is worn portrait, and skipping the
//  transpose frees the CPU budget for 60 Hz animations.
//
//  LVGL runs in its own FreeRTOS task. Any other task that touches lv_* objects
//  must hold ux_port_lock().
// ════════════════════════════════════════════════════════════════════════════════
#include <stdint.h>
#include "lvgl.h"
#include "screen_ctl.h"

bool ux_port_begin();                       // panel + touch + LVGL core + display + input + task

void ux_port_lock();                        // recursive: wrap every lv_* call made outside the LVGL task
void ux_port_unlock();
void ux_port_unlock_quiet();                 // release without waking the render task (periodic polls)

void ux_port_low_ram(bool on);              // smaller draw buffers while the wake word engine runs
void ux_port_swallow_touch();               // ignore the finger that woke the screen until it lifts

// Measured frames per second (updated once per second by the LVGL task).
int  ux_port_fps();

// ── Always-On Display ─────────────────────────────────────────────────────────
// AOD is a firmware-side render path: when active, the LVGL task renders ONLY
// the low-power clock (black background, dim, 1 fps) instead of the full UI,
// which is what makes all-day battery possible. Tapping the screen wakes the
// full UI. "Raise/tap to wake" and the tap-to-sleep gesture live in power
// policy (ux_runtime); this port only provides the render loop switch.
void ux_port_aod_set(bool on);              // AOD panel mode (lit, touch task parked); os_aod draws it
bool ux_port_aod_active();

// IScreenCtl implementation for PowerManager
IScreenCtl* ux_port_screen();
