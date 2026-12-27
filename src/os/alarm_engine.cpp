#include "os/alarm_engine.h"
#include "os/os_storage.h"
#include "os/os_port.h"
#include "os/os_util.h"
#include <string.h>

#define FIRED_PATH "alarms/fired.bin"
OsAlarmEngine alarmEngine;

static int32_t alarm_hash(const char* id) { return (int32_t)os_crc32((const uint8_t*)id, strlen(id)); }

void OsAlarmEngine::load() {
  _n = 0;
  uint8_t buf[4 + sizeof(F) * OS_MAX_ALARMS * 2];
  int n = os_fs_read(FIRED_PATH, buf, sizeof buf);
  if (n < 4 || memcmp(buf, "AFD1", 4) != 0) return;
  int cnt = (n - 4) / (int)sizeof(F);
  if (cnt > OS_MAX_ALARMS * 2) cnt = OS_MAX_ALARMS * 2;
  memcpy(_f, buf + 4, sizeof(F) * cnt); _n = cnt;
}
void OsAlarmEngine::persist() {
  uint8_t buf[4 + sizeof(F) * OS_MAX_ALARMS * 2];
  memcpy(buf, "AFD1", 4); memcpy(buf + 4, _f, sizeof(F) * _n);
  os_fs_write_atomic(FIRED_PATH, buf, 4 + sizeof(F) * _n);
}
bool OsAlarmEngine::has(int32_t id, int64_t next) const {
  for (int i = 0; i < _n; i++) if (_f[i].id == id && _f[i].next == next) return true;
  return false;
}
void OsAlarmEngine::prune() {
  int w = 0;
  for (int i = 0; i < _n; i++) {
    bool keep = false;
    for (int j = 0; j < taskMirror.alarmCount() && !keep; j++) {
      OsAlarmRec a; if (taskMirror.alarmAt(j, &a) && alarm_hash(a.id) == _f[i].id && a.nextLocal == _f[i].next) keep = true;
    }
    if (keep) _f[w++] = _f[i];
  }
  if (w != _n) { _n = w; persist(); }
}
int OsAlarmEngine::poll(int64_t now, OsAlarmDecision* out, int cap) {
  if (now <= 0) return 0;
  int k = 0; bool dirty = false;
  for (int j = 0; j < taskMirror.alarmCount() && k < cap; j++) {
    OsAlarmRec a;
    if (!taskMirror.alarmAt(j, &a) || !a.enabled || a.nextLocal <= 0 || a.nextLocal > now) continue;
    int32_t id = alarm_hash(a.id);
    if (has(id, a.nextLocal)) continue;
    if (_n >= OS_MAX_ALARMS * 2) prune();           // stale records first: a live one falling out would ring again
    if (_n >= OS_MAX_ALARMS * 2) { for (int i = 0; i + 1 < _n; i++) _f[i] = _f[i + 1]; _n--; }
    _f[_n++] = {id, a.nextLocal}; dirty = true;
    OsAlarmDecision& d = out[k++];
    d.alarmId = id; os_strlcpy(d.key, sizeof d.key, a.id); d.nextLocal = a.nextLocal; d.repeat = a.repeat;
    d.missed = (now - a.nextLocal) > OS_CFG_ALARM_MISSED_WINDOW_S;
    os_strlcpy(d.label, sizeof d.label, a.label);
  }
  if (dirty) persist();                       // persisted BEFORE the caller rings: a crash during the ring cannot re-ring on reboot
  return k;
}
