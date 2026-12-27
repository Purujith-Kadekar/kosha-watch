#pragma once
// ═══════════════════════════════════════════════════════════════════════════════
//  os_apphost.h — the kernel's app lifecycle.
//
//   WatchApp::create  -> (page built, pushed on the nav stack)
//   WatchApp::resume  -> foreground and visible
//   WatchApp::suspend -> covered (e.g. the control panel / a modal) — stop animations, keep state
//   WatchApp::destroy -> the app's page tree is being deleted; free everything.
//
//  Only ONE app is foreground. Everything that must always work (clock, alarms, link, lock) lives in the kernel,
//  not in apps. The host guarantees on stop:  event subscriptions removed, LVGL timers registered through the
//  AppCtx deleted, and (device builds) a heap-delta check that logs a leak if an app does not give its memory back.
//
//  HONEST SCOPE: this is lifecycle isolation, not memory protection. All apps share one address space on the
//  ESP32-S3 (no MMU). Secrets live in VaultCore; apps never receive keys.
// ═══════════════════════════════════════════════════════════════════════════════
#include <stdint.h>
#include <stddef.h>
#include "lvgl.h"

struct OsAppInfo {
  const char* id;            // "vault", "tasks" ...
  const char* name;          // shown under the launcher icon
  const char* icon;          // UX_I_* glyph (icon font)
  uint8_t     accent;        // 0..5 palette slot for the tile
  bool        needsUnlock;   // true = only reachable while the device is unlocked (all of them, today)
};

class AppCtx;                // handed to the app: owns its timers/subscriptions
struct OsEvent;

class WatchApp {
public:
  virtual ~WatchApp() {}
  virtual const OsAppInfo& info() const = 0;
  virtual lv_obj_t* create(AppCtx& ctx) = 0;     // build the root page (NOT yet pushed); host pushes it
  virtual void resume() {}
  virtual void suspend() {}
  virtual void destroy() {}                      // page is about to be deleted
  virtual bool onBack() { return false; }        // return true if the app consumed "back" itself (e.g. closed a sub-view)
  // NOTE: onBack() is only reached through OsAppHost::back(); the edge swipe does not call it yet.
  virtual lv_obj_t* buildWidget(lv_obj_t* parent) { (void)parent; return nullptr; }   // locked-shell widget page
  virtual void onEvent(const OsEvent& ev) { (void)ev; }      // every kernel event while in the foreground (UI task)
  virtual bool wantsAlwaysOn() const { return false; }       // read by os_power via foregroundWantsAlwaysOn()
};

typedef void (*OsTimerFn)(void* user);

class AppCtx {
public:
  explicit AppCtx(int appIndex) : _idx(appIndex) {}
  // timers created here are deleted automatically when the app stops
  lv_timer_t* timer(lv_timer_cb_t cb, uint32_t periodMs, void* user);
  // event subscriptions made here are removed automatically
  int  subscribe(void (*fn)(const struct OsEvent&, void*), void* user, uint32_t mask);
  // a top-layer object the app created itself (lv_layer_top): deleted when the app stops
  bool own(lv_obj_t* overlay);
  int  index() const { return _idx; }
  void releaseAll();
  int  timerCount() const { return _nt; }
private:
  static void ownedDeleted(lv_event_t* e);
  int _idx; lv_timer_t* _t[8] = {nullptr}; int _nt = 0; lv_obj_t* _own[8] = {nullptr};
};

namespace OsAppHost {
  void registerApp(WatchApp* a);                 // static registration at boot, order = launcher order
  int  count();
  WatchApp* app(int i);
  int  find(const char* id);                     // -1 if unknown
  bool launch(int index);                        // pushes the app page; false if busy / locked / unknown
  void stopForeground();                         // tears down the foreground app (Home / lock / BOOT)
  int  foreground();                             // index or -1
  bool back();                                   // edge-swipe back: app gets first refusal, else pops/leaves
  void onPagePopped(lv_obj_t* revealed);         // nav hook: the shell page below the app was revealed
  void service(uint32_t nowMs);                  // UI task: deferred leak check
  bool foregroundWantsAlwaysOn();
  uint32_t leakWarnings();                       // heap-delta guard hits (device only)
  void resetForTest();
}
