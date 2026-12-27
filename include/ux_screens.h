#pragma once
// Screens of the SecureVault UI.
#include "ux_theme.h"
#include "ux_backend.h"      // UxMode

lv_obj_t* ux_lock_page();                 // PIN screen (scrambled keypad)
int ux_lock_slot_of(int digit);           // digit -> keypad slot (scramble probe; harness uses it)
lv_obj_t* ux_list_page();                 // vault list (filter chips, kinetic scroll)
void ux_list_set_filter(int f);          // switch the live list's filter (test hook)
// Search (test hooks — the real entry point is the magnifier chip in the UI):
void ux_list_search_open_hook();         // enter search mode (shows bar + keyboard)
void ux_list_search_close_hook();        // leave search mode (chips return)
void ux_list_search_type(char c);        // append a character to the query
void ux_list_search_backspace_hook();    // delete the last query character
bool ux_list_kbd_visible();              // keyboard overlay currently shown
int  ux_list_result_count();             // rows currently listed (after filter/search)
bool ux_list_search_active();            // search mode on? (nav closes it on back)
const char* ux_list_query();             // current query text (harness check)
void ux_list_on_nav_pop();               // nav calls this when the list is re-revealed
lv_obj_t* ux_detail_page(int entryIdx);   // one entry; tap a secret to reveal

void ux_app_start();                      // builds the lock page and makes it the root
void ux_app_lock();                       // vault-only build: lock the vault. WatchOS build (OS_ENABLED): lock the whole device
void ux_vault_lock();                     // lock the vault page (lock page slides down, vault pages are destroyed)

// Settings (theme, auto-lock, haptics, brightness, clock format/time zone,
// screen timeout, change PIN, factory reset).
lv_obj_t* ux_settings_page();             // VAULT settings (auto-lock, vault PIN, reset); vault app only
lv_obj_t* ux_display_settings_page();      // system display settings (theme, brightness, clock, vibration)
lv_obj_t* ux_vault_menu_page();            // Dashboard, AP mode, vault settings, lock (reached from the unlocked list)
bool ux_list_alive();                      // true while an UNLOCKED vault list exists
void ux_vault_overlays_close();            // close vault dialogs that live on the top layer
lv_obj_t* ux_about_page();                 // About (version, entries, crypto, board)
// Info pages shown when a connection mode starts (SSID/password/code for AP,
// pair-code for Dashboard) — the equivalents of the original AP_INFO and
// DASHBOARD_CODE screens, pushed by the runtime's processModeSwitch().
// v5.7: they carry the original's controls (BACK / NEW SSID / QR / NEW CODE
// + live connection status); ux_qr_page is the full-screen WiFi QR.
lv_obj_t* ux_apinfo_page();
lv_obj_t* ux_dashinfo_page();
lv_obj_t* ux_qr_page(const char* ssid, const char* password);
void ux_modeinfo_show(UxMode m);          // runtime calls this after a successful mode switch
bool ux_modeinfo_open(UxMode m);          // true while that mode's info page is alive in the stack
void ux_modeinfo_sync(UxMode running);    // runtime, when idle: page up exactly while the mode runs

// Control panel (swipe down from the top edge).
void ux_panel_init();
void ux_panel_open();
void ux_panel_set_row(int height, void (*build)(lv_obj_t* box), bool (*refresh)());   // optional extra row (call before init)
void ux_panel_set_gate(bool (*allowed)());   // WatchOS: restrict the dashboard to the apps for which allowed() is true (null = always)
void ux_panel_close();
bool ux_panel_is_open();
void ux_panel_reset();                    // force-close if a page change happens
void ux_panel_refresh_clock();           // repaint the panel clock (12/24h flip)

// Broadcast: 12/24-hour mode or time zone changed — repaint every clock.
void ux_clocks_changed();

// Bluetooth pairing prompt (top layer). onCancel is called if the user cancels.
void ux_pair_show(uint32_t code, void (*onCancel)(), void (*onConfirm)() = nullptr);   // onConfirm: adds a Pair button
void ux_pair_hide();
