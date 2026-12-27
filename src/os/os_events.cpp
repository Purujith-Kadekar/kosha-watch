#include "os/os_events.h"
#include "os/os_port.h"

namespace {
const int QN = 32, SUBS = 24;
OsEvent  q[QN];
int      qh = 0, qt = 0;
uint32_t dropped = 0;
struct Sub { OsEventFn fn; void* owner; void* user; uint32_t mask; int token; };
Sub subs[SUBS];
int nextToken = 1;
OsMutex* mx() { static OsMutex* m = os_mutex_new(); return m; }
// only the latest value matters for these
const uint32_t LATEST_ONLY = os_ev_bit(OS_EV_SNAPSHOT_COMMIT) | os_ev_bit(OS_EV_WIDGETS_COMMIT) | os_ev_bit(OS_EV_LINK_STATE) |
                             os_ev_bit(OS_EV_MINUTE_TICK) | os_ev_bit(OS_EV_SETTINGS_CHANGED) | os_ev_bit(OS_EV_BATTERY_LOW) |
                             os_ev_bit(OS_EV_POWER_STATE);
}

int os_events_subscribe_user(OsEventFn fn, void* owner, void* user, uint32_t mask) {
  OsLock l(mx());
  for (auto& s : subs) if (!s.fn) { s = {fn, owner, user, mask, nextToken++}; return s.token; }
  os_logf("[events] subscriber table full");
  return 0;
}
int os_events_subscribe(OsEventFn fn, void* owner, uint32_t mask) { return os_events_subscribe_user(fn, owner, owner, mask); }
void os_events_unsubscribe(int token) {
  OsLock l(mx());
  for (auto& s : subs) if (s.fn && s.token == token) s = {};
}
void os_events_unsubscribe_owner(void* owner) {
  OsLock l(mx());
  for (auto& s : subs) if (s.fn && s.owner == owner) s = {};
}
bool os_events_post(OsEventId id, int32_t a, int32_t b) {
  OsLock l(mx());
  if (LATEST_ONLY & os_ev_bit(id))
    for (int i = qh; i != qt; i = (i + 1) % QN) if (q[i].id == id) { q[i].a = a; q[i].b = b; return true; }
  int nx = (qt + 1) % QN;
  if (nx == qh) { if (dropped++ % 16 == 0) os_logf("[events] queue full, dropped event %d (total %lu)", (int)id, (unsigned long)dropped); return false; }
  q[qt] = {id, a, b}; qt = nx; return true;
}
int os_events_pump() {
  int n = 0;
  while (n < QN) {                  // bounded: a handler that re-posts cannot stall the UI task
    OsEvent e; Sub copy[SUBS]; int nc = 0;
    {
      OsLock l(mx());
      if (qh == qt) break;
      e = q[qh]; qh = (qh + 1) % QN;
      for (auto& s : subs) if (s.fn && (s.mask & os_ev_bit(e.id))) copy[nc++] = s;   // snapshot: handlers may (un)subscribe
    }
    for (int i = 0; i < nc; i++) {
      // a handler earlier in this very dispatch may have removed a later one: re-check it is still live
      bool live = false;
      { OsLock l(mx()); for (auto& s : subs) if (s.fn && s.token == copy[i].token) live = true; }
      if (live) copy[i].fn(e, copy[i].user);
    }
    n++;
  }
  return n;
}
uint32_t os_events_dropped() { return dropped; }
int os_events_subscriber_count() { OsLock l(mx()); int n = 0; for (auto& s : subs) if (s.fn) n++; return n; }
