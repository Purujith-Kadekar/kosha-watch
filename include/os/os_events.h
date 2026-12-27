#pragma once
// ═══════════════════════════════════════════════════════════════════════════════
//  os_events.h — kernel event bus.
//
//  THREADING CONTRACT (the rule the v3 review asked for):
//    * os_events_post()  — callable from ANY task (NimBLE host task, worker tasks, timers).
//                          Never touches LVGL, never allocates, never blocks long.
//    * os_events_pump()  — called ONLY from the UI task (inside the LVGL lock) once per loop.
//                          Subscribers therefore always run on the UI task and may use lv_*.
//  Subscriptions are owned: os_events_unsubscribe_owner(ctx) removes everything an app registered,
//  so an app that is stopped can never be called again (no dangling callbacks).
// ═══════════════════════════════════════════════════════════════════════════════
#include <stdint.h>
#define OS_HAVE_EV_POWER_STATE 1

enum OsEventId : uint16_t {
  OS_EV_NONE = 0,
  OS_EV_SNAPSHOT_COMMIT,   // a = tasks, b = alarms          (task mirror replaced)
  OS_EV_WIDGETS_COMMIT,    // a = rev                        (widget store replaced)
  OS_EV_LINK_STATE,        // a = OsLinkState                (companion link)
  OS_EV_VOICE_STATE,       // a = OsVoiceState, b = note id
  OS_EV_ALARM_RING,        // a = alarm id, b = 1 if "missed" (late) else 0
  OS_EV_MINUTE_TICK,       // a = local minute-of-day
  OS_EV_HOUR_TICK,
  OS_EV_BATTERY_LOW,       // a = percent
  OS_EV_LOCKED,            // device locked
  OS_EV_UNLOCKED,          // device unlocked
  OS_EV_APP_STARTED,       // a = app index
  OS_EV_APP_STOPPED,       // a = app index
  OS_EV_SETTINGS_CHANGED,  // theme / clock format / tz
  OS_EV_NOTIFY,            // a = OsNotifyKind (banner already queued by os_notify)
  OS_EV_VOICE_SENT,        // a = note id (board ACKed the upload)
  OS_EV_VOICE_FAILED,      // a = note id
  OS_EV_POWER_STATE,       // a = OsPowerState (posted by os_power)
  OS_EV__COUNT
};

static_assert(OS_EV__COUNT <= 32, "event masks are 32 bits");

struct OsEvent { OsEventId id; int32_t a; int32_t b; };
typedef void (*OsEventFn)(const OsEvent& ev, void* ctx);

int  os_events_subscribe(OsEventFn fn, void* owner, uint32_t idMask = 0xFFFFFFFFu);   // returns token (>0) or 0 if full
// Same, but the callback receives `user`; `owner` is only the key for unsubscribe_owner().
int  os_events_subscribe_user(OsEventFn fn, void* owner, void* user, uint32_t idMask);
void os_events_unsubscribe(int token);
void os_events_unsubscribe_owner(void* owner);
// State-like events (link, commits, minute, settings, battery, power) replace a still-queued one of the same id.
bool os_events_post(OsEventId id, int32_t a = 0, int32_t b = 0);                      // false = queue full (event dropped, logged)
int  os_events_pump();                                                                // returns number dispatched
uint32_t os_events_dropped();
int  os_events_subscriber_count();
inline uint32_t os_ev_bit(OsEventId id) { return 1u << (uint32_t)id; }
