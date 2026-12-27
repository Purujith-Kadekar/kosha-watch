#include "ux_screens.h"
#include "ux_widgets.h"
#include "ux_nav.h"
#if defined(OS_ENABLED) && OS_ENABLED
#include "os/os_chrome.h"
#endif

static UxBackend* s_backend = nullptr;
UxBackend& ux_backend() { return *s_backend; }
void ux_set_backend(UxBackend* b) { s_backend = b; }

static void status_timer_cb(lv_timer_t*) { ux_status_refresh(); }

void ux_app_start() {
  lv_obj_t* scr = lv_screen_active();
  lv_obj_set_style_bg_color(scr, lv_color_black(), 0);
  lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
  lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
  ux_nav_init();
  ux_panel_init();                                   // control panel (swipe down from the top edge)
  lv_timer_create(status_timer_cb, 1000, nullptr);
  ux_nav_set_root(ux_lock_page());
}

// 12/24-hour mode or time zone changed: force every live clock to repaint.
// (Title bars are handled by ux_status_refresh_all itself; the lock screen
// exposes a hook, the panel a direct refresh.)
void ux_clocks_changed() {
  extern void ux_lock_refresh_clock();
  ux_lock_refresh_clock();
  ux_panel_refresh_clock();
}

// Lock the VAULT: the lock page slides down over the vault pages, which are destroyed.
void ux_vault_lock() {
  s_backend->lockVault();
  ux_vault_overlays_close();
#if defined(OS_ENABLED) && OS_ENABLED
  os_overlays_dismiss_app();                         // an open confirm / Change PIN dialog must not outlive the lock
#endif
  ux_panel_reset();                                  // never leave the panel open over the lock page
  ux_nav_lock_to(ux_lock_page());
}

#if defined(OS_ENABLED) && OS_ENABLED
// WatchOS build: "lock" from the control panel / PWR key / standby means lock the whole DEVICE (apps stopped, vault closed).
void os_lock_device(bool animate);
void ux_app_lock() { os_lock_device(true); }
#else
void ux_app_lock() { ux_vault_lock(); }
#endif
