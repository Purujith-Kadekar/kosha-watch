// App registry: launcher order. Adding an app = one class + one line here.
#include "os/os_apphost.h"
#include "os/os_events.h"
void os_clock_on_notify(); void os_clock_on_lock();
WatchApp* os_app_vault(); WatchApp* os_app_tasks(); WatchApp* os_app_notes(); WatchApp* os_app_games(); WatchApp* os_app_clock(); WatchApp* os_app_settings(); WatchApp* os_app_music();
void os_register_apps() {
  OsAppHost::registerApp(os_app_vault());
  OsAppHost::registerApp(os_app_tasks());
  OsAppHost::registerApp(os_app_notes());
  OsAppHost::registerApp(os_app_clock());
  OsAppHost::registerApp(os_app_music());
  OsAppHost::registerApp(os_app_games());
  OsAppHost::registerApp(os_app_settings());
  // One permanent subscription for the app-layer pieces that must work with every app closed.
  static int owner;
  os_events_subscribe([](const OsEvent& e, void*) {
    if (e.id == OS_EV_LOCKED) os_clock_on_lock();
    else os_clock_on_notify();                       // os_timers_service() posts a notice when the countdown ends
  }, &owner, os_ev_bit(OS_EV_NOTIFY) | os_ev_bit(OS_EV_LOCKED));
}
