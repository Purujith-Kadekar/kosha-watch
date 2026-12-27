#pragma once
// ═══════════════════════════════════════════════════════════════════════════════
//  shell.h — WatchOS shell (LVGL): watch face + widget pager, launcher, PIN pad, boot/kernel glue.
//  Everything here runs on the UI task (inside ux_port_lock()) except os_service(), which runs on the
//  Arduino loop task and never touches LVGL.
// ═══════════════════════════════════════════════════════════════════════════════
#include <stdint.h>
#include "lvgl.h"
#include "ux_widgets.h"
#include "os/ventuno_link.h"
#include "os/voice_notes.h"
#include "os/os_apphost.h"
#include "os/os_unlock.h"

// ---- boot / kernel ----------------------------------------------------------
struct OsHostHooks {                      // services only the firmware runtime can provide
  void (*wakeScreen)();                   // alarm / notification must light the panel
  void (*keepAwake)();                    // user is interacting with a shell screen
  void (*writeUtc)(int64_t utc);          // board clock sync -> RTC
  bool (*faceVisible)();                  // optional: false while the screen is off / AOD (pauses the second-hand sweep)
};
struct OsBootCfg {
  VlTransport* linkTransport;             // NimBLE binding (device) or a simulator (host); may be null
  MicSource*   mic;                       // ES7210 (device) or synthetic; may be null
  const char*  fwVersion;
  OsHostHooks  hooks;
  OsVoiceEngine*     voiceEngine;           // null until the ESP-SR port is wired in
  OsSpeakerVerifier* speaker;               // null until the speaker model is wired in
};
void os_boot(const OsBootCfg& cfg);       // 1x at start-up, under ux_port_lock(); builds the face as root
void os_service();                        // loop task, every iteration (CRC/JSON/flash/alarm poll/voice pump)
void os_ui_tick();                        // UI task, ~every frame: event pump, unlock chain, banners (under the lock)
void os_home();                           // Home: leave the app / launcher
void os_lock_device(bool animate);        // lock everything (apps stopped, vault locked) and show the face
void os_alerts_dismiss();                 // close a ringing alarm and the "Timer done" card (PWR press)
void os_screen_event(bool on);            // runtime: panel went dark / lit (drives the re-lock timer)
void os_open_launcher();                  // unlocked: push the launcher
void os_begin_unlock();                   // locked: start the unlock chain (PIN pad / first-run setup)
void os_open_after_unlock(const char* appId);  // open an app, asking for the PIN first if locked ("clock-timer" = Clock on Timer)
bool os_on_face();                        // the face is the visible root
int  os_relock_ms();
void os_set_relock_ms(int ms);

// ---- notifications / alarm --------------------------------------------------
enum class OsNotifyKind : uint8_t { Info, Task, Alarm, Voice, Warn };
void os_notify(OsNotifyKind k, const char* title, const char* body);   // banner on the top layer (4 s), queued
// The most recent notice (for the face's notification strip). false = none yet. ageSec = seconds since it arrived.
bool os_last_notice(char* out, size_t cap, uint32_t* ageSec);
// Complication tap: locked -> start the unlock flow; unlocked -> open the app ("tasks", "notes", "clock", "2048", "settings", "vault").
void os_face_open_app(const char* appId);

// ---- pages -------------------------------------------------------------------
enum class PinPadMode : uint8_t { Unlock, Verify, SetNew, Recovery, SetRecovery };   // the last two: recovery code
typedef void (*PinPadDone)(bool ok, const char* pin, void* ctx);
lv_obj_t* os_pinpad_page(PinPadMode m, const char* title, PinPadDone done, void* ctx);
lv_obj_t* os_face_page();
// ---- voice unlock screens (shell_voice.cpp) ----
lv_obj_t* os_voice_unlock_page(PinPadDone done);     // listening screen; the chain must already be in the Voice step
void      os_voice_settings_open();                  // unlocked only: asks for the PIN, then the voice settings
void      os_voice_cancel(bool includeRecovery = true);   // mic off; a locked watch goes back to the face, locked
bool      os_voice_mic_active();                     // unlock, test or enrolment is using the microphone
MicSource* os_shell_mic();                           // enrolment capture source
bool      os_clock_alerting();                       // "Timer done" card is up (apps/app_clock.cpp)
void      os_clock_request_tab(int tab);             // the next Clock launch opens on this tab (1 = Timer)
bool        os_ring_active();                        // a reminder / alarm is ringing (os_core.cpp)
const char* os_ring_label();                         // its label, or nullptr
void      os_face_wake();                            // AOD is ending: bring the face up to date before its first frame
#define OS_HAVE_FACE_SHIFT 1
void      os_face_set_shift(int dx, int dy);         // AOD burn-in offset of the face page
bool      os_face_dial_showing();                    // the analog dial is what is on screen
float     os_face_probe_second_deg();                // test hook: last drawn second-hand angle (deg), -1 if no hands
lv_obj_t* os_launcher_page();
void      os_face_select(int builtinIdx);            // persists; takes effect next time the face is built
int       os_face_selected();
// SD packs
int       os_face_pack_scan(char names[][24], int cap);   // validated pack names found in @sd/FACES (host + device)
bool      os_face_pack_use(const char* name);

// ---- shared app chrome ------------------------------------------------------
lv_obj_t* os_app_page(const char* title);            // page + title bar (battery / title / clock)
lv_obj_t* os_scroll_body(lv_obj_t* page);            // scrollable column under the title bar
lv_obj_t* os_row(lv_obj_t* parent, const char* title, const char* sub, const char* icon, lv_color_t iconCol);   // tappable-ready card
lv_obj_t* os_pill_button(lv_obj_t* parent, const char* text, int w, UxTapFn fn, void* ctx, bool danger = false);
const char* os_link_text(OsLinkState s);
lv_color_t os_accent(int slot);
lv_color_t os_text_on(lv_color_t bg);                // black on a light fill, white on a dark one (selected tabs / buttons)
bool       os_face_visible();                        // false while the panel is dark or the AOD frame is showing (pauses face animation)
