#pragma once
// ═══════════════════════════════════════════════════════════════════════════════
//  os_aod.h — always-on display: a grey analog dial on black, and the transition to/from the full UI.
//
//  UI TASK ONLY: call everything here with the LVGL lock held.
//
//  It is one overlay object on lv_layer_top(). The panel must stay ON while it is active (this module never
//  switches the panel). While the AOD is steady, LVGL invalidation is switched off except for this module's own
//  once-a-minute redraw, so widgets underneath that keep updating cost nothing. Every way out goes through
//  os_aod_exit_animated() or os_aod_cancel(), which switch it back on.
// ═══════════════════════════════════════════════════════════════════════════════
#include <stdint.h>

#define OS_AOD_TRANSITION_MS 400

struct OsAodHooks {                          // any may be null
  void    (*setBrightness)(uint8_t level);
  uint8_t (*panelBrightness)();              // level the panel is at right now (start of the fade down)
  uint8_t (*userBrightness)();               // level to come back to
  bool    (*dialShowing)();                  // true: the analog face is what is on screen -> keep the dial solid
  void    (*setFaceShift)(int dx, int dy);   // burn-in offset applied to the full face too, so hands never move
};
void os_aod_set_hooks(const OsAodHooks& h);

// AOD brightness as a panel register value, set by the slider in Settings.
#define OS_AOD_BRIGHT_MIN      0x08
#define OS_AOD_BRIGHT_MAX      0x90
#define OS_AOD_BRIGHT_DEFAULT  0x20
uint8_t os_aod_brightness();
void    os_aod_set_brightness(int level);    // clamped and saved
void    os_aod_preview_brightness(int level); // panel only, while the slider is held; the caller restores

void os_aod_enter();               // fade from the UI to the AOD (reverses an exit in flight)
void os_aod_exit_animated();       // fade back (reverses an enter in flight)
void os_aod_minute_tick();         // redraws only if the minute changed; also driven by an internal 1 s timer
void os_aod_cancel();              // drop the overlay at once (panel going really off)

// Burn-in protection for a screen held dim on external power: moves the pages a few pixels once a minute.
// Call about once a second with on=true while held and dim; on=false puts everything back.
void os_idle_shift(bool on, uint32_t nowMs);

bool os_aod_active();              // overlay exists (entering, steady or exiting)
bool os_aod_steady();              // fully in AOD: the renderer may sleep
