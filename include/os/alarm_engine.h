#pragma once
// alarm_engine.h — decides WHEN an alarm rings. Pure logic over the task mirror; fully host-tested.
//
//  The v3 design said "rings when local clock >= next". Taken literally that re-rings forever if the board is
//  away (the resync that moves `next` forward can't happen) and again after every reboot. So:
//    * every ring is recorded as (alarm id, next) in a persisted "fired" set; the same pair never rings twice,
//    * a ring up to OS_CFG_ALARM_MISSED_WINDOW_S late still rings; older ones are reported once as "missed",
//    * a fresh snapshot with a new `next` for the same alarm id is a NEW pair and rings normally.
#include <stdint.h>
#include "os/task_mirror.h"

// alarmId is a 32-bit hash of the board's string id (event payloads are int32); key is the id itself.
struct OsAlarmDecision { int32_t alarmId; int64_t nextLocal; bool missed; OsRepeat repeat; char label[OS_TITLE_MAX]; char key[VL_ID_MAX]; };

class OsAlarmEngine {
public:
  void load();
  int  poll(int64_t nowLocal, OsAlarmDecision* out, int cap);     // call about once a second; nowLocal = 0 (RTC unset) -> nothing
  void prune();                                                   // drop fired entries that no longer exist in the mirror
  int  firedCount() const { return _n; }
private:
  struct F { int32_t id; int64_t next; };
  bool has(int32_t id, int64_t next) const;
  void persist();
  F _f[OS_MAX_ALARMS * 2];
  int _n = 0;
};
extern OsAlarmEngine alarmEngine;
