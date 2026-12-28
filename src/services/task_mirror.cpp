#include "os/task_mirror.h"
#include "os/os_port.h"
#include "os/os_storage.h"
#include "os/os_time.h"
#include "os/os_util.h"
#include "os/os_events.h"
#include "os/ventuno_link_json.h"
#include <string.h>
#include <stdio.h>
#include <algorithm>

#define SNAP_PATH "ventuno/snapshot.json"
#define LOCAL_PATH "ventuno/local.json"

namespace {
struct Data {                                   // one complete planner state (~6 KB: never on a task stack)
  uint32_t rev; int nt, na;
  OsTask tasks[OS_MAX_TASKS];
  OsAlarmRec alarms[OS_MAX_ALARMS];
};
}
struct TaskMirror::Impl {
  OsMutex* mx;
  bool synced;
  uint32_t bytes, crc;
  Data s;                                       // the board's planner
  Data loc;                                     // added on the watch
};
TaskMirror taskMirror;

TaskMirror::Impl* TaskMirror::d() const {
  if (!_d) {                                    // first use is begin() on the boot path, before any other task reads
    _d = (Impl*)os_alloc_bulk(sizeof(Impl));
    memset(_d, 0, sizeof(Impl));
    _d->mx = os_mutex_new();
  }
  return _d;
}

static bool valid_date(const char* s) {            // "" or YYYY-MM-DD
  if (!s[0]) return true;
  int64_t t; char buf[24]; snprintf(buf, sizeof buf, "%s 00:00", s);
  return strlen(s) == 10 && os_parse_local_datetime(buf, &t);
}
static bool valid_time(const char* s) { if (!s[0]) return true; int m; return os_parse_hhmm(s, &m); }

// Ids are echoed back inside ops: refuse anything that would not survive the round trip.
static bool copy_id(char* out, const char* s) {
  size_t n = s ? strlen(s) : 0;
  if (n == 0 || n >= VL_ID_MAX) return false;
  for (size_t i = 0; i < n; i++) if ((uint8_t)s[i] < 0x21 || (uint8_t)s[i] > 0x7E || s[i] == '"' || s[i] == '\\') return false;
  memcpy(out, s, n + 1); return true;
}
// Truncate to the field size without splitting a UTF-8 sequence.
static void copy_text(char* out, size_t cap, const char* s) {
  size_t n = strlen(s);
  if (n >= cap) { n = cap - 1; while (n && ((uint8_t)s[n] & 0xC0) == 0x80) n--; }
  memcpy(out, s, n); out[n] = 0;
}

bool TaskMirror::validateAndParse(const char* json, size_t len, Impl* out, char* why, size_t whyCap) {
  auto bad = [&](const char* m) { if (why) os_strlcpy(why, whyCap, m); return false; };
  JsonDocument doc(VlPsramAllocator::instance());
  if (deserializeJson(doc, json, len)) return bad("json");
  if (!doc["v"].isNull() && doc["v"].as<int>() != 1) return bad("version");
  if (!doc["rev"].is<uint32_t>()) return bad("rev");
  JsonArray ta = doc["tasks"].as<JsonArray>();
  JsonArray aa = doc["alarms"].as<JsonArray>();
  if (ta.isNull() || aa.isNull()) return bad("arrays");
  if ((int)ta.size() > OS_MAX_TASKS || (int)aa.size() > OS_MAX_ALARMS) return bad("too many");
  Data& s = out->s;
  s.rev = doc["rev"].as<uint32_t>();
  s.nt = s.na = 0;
  for (JsonObject o : ta) {
    OsTask& t = s.tasks[s.nt];
    memset(&t, 0, sizeof t);
    if (!copy_id(t.id, o["id"].as<const char*>()) || !o["title"].is<const char*>()) return bad("task fields");
    copy_text(t.title, sizeof t.title, o["title"].as<const char*>());
    if (!t.title[0]) os_strlcpy(t.title, sizeof t.title, "(untitled)");     // one blank row must not block the whole planner
    const char* dt = o["date"] | ""; const char* tm = o["time"] | "";
    if (strlen(dt) > 10 || strlen(tm) > 5) return bad("date/time length");
    os_strlcpy(t.date, sizeof t.date, dt); os_strlcpy(t.time, sizeof t.time, tm);
    if (!valid_date(t.date) || !valid_time(t.time)) return bad("date/time");
    t.done = o["done"] | false;
    for (int j = 0; j < s.nt; j++) if (!strcmp(s.tasks[j].id, t.id)) return bad("dup task id");
    s.nt++;
  }
  for (JsonObject o : aa) {
    OsAlarmRec& a = s.alarms[s.na];
    memset(&a, 0, sizeof a);
    if (!copy_id(a.id, o["id"].as<const char*>())) return bad("alarm fields");
    const char* lb = o["label"] | "";
    copy_text(a.label, sizeof a.label, lb[0] ? lb : "Alarm");
    const char* tm = o["time"] | "";
    if (strlen(tm) > 5 || !valid_time(tm)) return bad("alarm time");
    os_strlcpy(a.time, sizeof a.time, tm);
    const char* k = o["kind"] | "once";
    a.repeat = (!k[0] || !strcmp(k, "once")) ? OsRepeat::Once : !strcmp(k, "daily") ? OsRepeat::Daily
             : !strcmp(k, "weekly") ? OsRepeat::Weekly : OsRepeat::Other;
    a.enabled = o["enabled"] | false;
    const char* nx = o["next"] | "";
    a.nextLocal = 0;
    if (nx[0] && !os_parse_local_datetime(nx, &a.nextLocal)) return bad("next");
    for (int j = 0; j < s.na; j++) if (!strcmp(s.alarms[j].id, a.id)) return bad("dup alarm id");
    s.na++;
  }
  // Board order contract: tasks (done,date,time,id); alarms (enabled desc,next,id). Re-apply it so a mis-ordered
  // snapshot can never reorder the UI differently from the board.
  std::sort(s.tasks, s.tasks + s.nt, [](const OsTask& x, const OsTask& y) {
    if (x.done != y.done) return !x.done;
    int c = strcmp(x.date, y.date); if (c) return c < 0;
    c = strcmp(x.time, y.time); if (c) return c < 0;
    return strcmp(x.id, y.id) < 0; });
  std::sort(s.alarms, s.alarms + s.na, [](const OsAlarmRec& x, const OsAlarmRec& y) {
    if (x.enabled != y.enabled) return x.enabled;
    if (x.nextLocal != y.nextLocal) return x.nextLocal < y.nextLocal;
    return strcmp(x.id, y.id) < 0; });
  return true;
}

bool TaskMirror::loadFromFlash() {
  Impl* me = d();
  char* buf = (char*)os_alloc_bulk(VL_SNAPSHOT_MAX);
  Impl* tmp = (Impl*)os_alloc_bulk(sizeof(Impl));
  bool ok = false;
  if (buf && tmp) {
    int n = os_fs_read(SNAP_PATH, buf, VL_SNAPSHOT_MAX);
    if (n > 0) {
      if (validateAndParse(buf, (size_t)n, tmp, nullptr, 0)) {
        OsLock l(me->mx);
        me->s = tmp->s; me->synced = true; me->bytes = (uint32_t)n; me->crc = os_crc32(buf, (size_t)n);
        ok = true;
      } else os_logf("[mirror] stored snapshot invalid, ignoring");
    }
  }
  os_free_bulk(buf); os_free_bulk(tmp);
  loadLocal();
  return ok;
}

OsCommit TaskMirror::commit(const char* json, size_t len, char* why, size_t whyCap, OverlayFn overlay, void* ctx) {
  Impl* me = d();
  Impl* tmp = (Impl*)os_alloc_bulk(sizeof(Impl));           // candidate lives off to the side — d is untouched until verified
  if (!tmp) return OsCommit::StorageError;
  char local[24]; if (!why) { why = local; whyCap = sizeof local; }
  if (whyCap) why[0] = 0;
  OsCommit r = OsCommit::Ok;
  uint32_t crc = os_crc32(json, len);
  if (!validateAndParse(json, len, tmp, why, whyCap)) r = !strcmp(why, "json") ? OsCommit::ParseError : OsCommit::Invalid;
  else {
    bool same;                                              // the board re-sends on `want`: skip the flash write
    { OsLock l(me->mx); same = me->synced && me->bytes == len && me->crc == crc; }
    if (!same && !os_fs_write_atomic(SNAP_PATH, json, len)) { r = OsCommit::StorageError; os_strlcpy(why, whyCap, "storage"); }
  }
  int nt = 0, na = 0;
  if (r == OsCommit::Ok) {
    OsLock l(me->mx);
    me->s = tmp->s; me->synced = true; me->bytes = (uint32_t)len; me->crc = crc;
    nt = me->s.nt; na = me->s.na;
    if (overlay) overlay(ctx);
  }
  os_free_bulk(tmp);
  if (r == OsCommit::Ok) os_events_post(OS_EV_SNAPSHOT_COMMIT, nt, na);
  return r;
}

// ── merged view: the watch's own items first, then the board's ──
int TaskMirror::taskCount() const { Impl* m = d(); OsLock l(m->mx); return m->loc.nt + m->s.nt; }
int TaskMirror::alarmCount() const { Impl* m = d(); OsLock l(m->mx); return m->loc.na + m->s.na; }
int TaskMirror::boardTaskCount() const { Impl* m = d(); OsLock l(m->mx); return m->s.nt; }
int TaskMirror::boardAlarmCount() const { Impl* m = d(); OsLock l(m->mx); return m->s.na; }
bool TaskMirror::taskAt(int i, OsTask* o) const {
  Impl* m = d(); OsLock l(m->mx);
  if (i < 0 || i >= m->loc.nt + m->s.nt) return false;
  *o = i < m->loc.nt ? m->loc.tasks[i] : m->s.tasks[i - m->loc.nt]; return true;
}
bool TaskMirror::alarmAt(int i, OsAlarmRec* o) const {
  Impl* m = d(); OsLock l(m->mx);
  if (i < 0 || i >= m->loc.na + m->s.na) return false;
  *o = i < m->loc.na ? m->loc.alarms[i] : m->s.alarms[i - m->loc.na]; return true;
}
uint32_t TaskMirror::rev() const { Impl* m = d(); OsLock l(m->mx); return m->s.rev; }
bool TaskMirror::everSynced() const { Impl* m = d(); OsLock l(m->mx); return m->synced; }
bool TaskMirror::hasData() const { Impl* m = d(); OsLock l(m->mx); return m->synced || m->loc.nt || m->loc.na; }
uint32_t TaskMirror::snapshotBytes() const { Impl* m = d(); OsLock l(m->mx); return m->bytes; }
uint32_t TaskMirror::snapshotCrc() const { Impl* m = d(); OsLock l(m->mx); return m->crc; }
int TaskMirror::localTaskCount() const { Impl* m = d(); OsLock l(m->mx); return m->loc.nt; }
int TaskMirror::localAlarmCount() const { Impl* m = d(); OsLock l(m->mx); return m->loc.na; }
int TaskMirror::pendingTasks() const {
  Impl* m = d(); OsLock l(m->mx); int n = 0;
  for (int i = 0; i < m->loc.nt; i++) if (!m->loc.tasks[i].done) n++;
  for (int i = 0; i < m->s.nt; i++) if (!m->s.tasks[i].done) n++;
  return n;
}

template <class T> static int index_of(const T* arr, int n, const char* id) {
  for (int i = 0; i < n; i++) if (!strcmp(arr[i].id, id)) return i;
  return -1;
}
template <class T> static void remove_at(T* arr, int& n, int i) { memmove(&arr[i], &arr[i + 1], sizeof(T) * (n - i - 1)); n--; }
// The next time the clock reads minuteOfDay, strictly after now.
static int64_t next_at(int64_t now, int minuteOfDay) {
  int64_t t = now - now % 86400 + (int64_t)minuteOfDay * 60;
  return t > now ? t : t + 86400;
}

bool TaskMirror::findTask(const char* id, OsTask* o) const {
  Impl* m = d(); OsLock l(m->mx); Data& s = isLocal(id) ? m->loc : m->s;
  int i = index_of(s.tasks, s.nt, id); if (i < 0) return false;
  if (o) *o = s.tasks[i];
  return true;
}
bool TaskMirror::findAlarm(const char* id, OsAlarmRec* o) const {
  Impl* m = d(); OsLock l(m->mx); Data& s = isLocal(id) ? m->loc : m->s;
  int i = index_of(s.alarms, s.na, id); if (i < 0) return false;
  if (o) *o = s.alarms[i];
  return true;
}
bool TaskMirror::setTaskDone(const char* id, bool done) {
  Impl* m = d(); OsLock l(m->mx); Data& s = isLocal(id) ? m->loc : m->s;
  int i = index_of(s.tasks, s.nt, id); if (i < 0) return false;
  s.tasks[i].done = done;
  if (isLocal(id)) saveLocal();
  return true;
}
bool TaskMirror::deleteTask(const char* id) {
  Impl* m = d(); OsLock l(m->mx); Data& s = isLocal(id) ? m->loc : m->s;
  int i = index_of(s.tasks, s.nt, id); if (i < 0) return false;
  remove_at(s.tasks, s.nt, i);
  if (isLocal(id)) saveLocal();
  return true;
}
bool TaskMirror::setAlarmEnabled(const char* id, bool on) {
  Impl* m = d(); OsLock l(m->mx); Data& s = isLocal(id) ? m->loc : m->s;
  int i = index_of(s.alarms, s.na, id); if (i < 0) return false;
  OsAlarmRec& a = s.alarms[i];
  a.enabled = on;
  if (isLocal(id)) {
    const int64_t now = os_time_local_seconds(); int mins = 0;
    if (on && now && a.nextLocal <= now && os_parse_hhmm(a.time, &mins)) a.nextLocal = next_at(now, mins);
    saveLocal();
  }
  return true;
}
bool TaskMirror::deleteAlarm(const char* id) {
  Impl* m = d(); OsLock l(m->mx); Data& s = isLocal(id) ? m->loc : m->s;
  int i = index_of(s.alarms, s.na, id); if (i < 0) return false;
  remove_at(s.alarms, s.na, i);
  if (isLocal(id)) saveLocal();
  return true;
}

static void new_id(char* out, size_t cap) {
  static uint32_t n = 0;
  snprintf(out, cap, "w~%lx-%lx-%x", (unsigned long)os_time_local_seconds(), (unsigned long)os_millis(), (unsigned)(++n & 0xFFF));
}
void TaskMirror::markSent(const char* id) {
  Impl* m = d(); OsLock l(m->mx); Data& s = m->loc;
  int i = index_of(s.tasks, s.nt, id); if (i >= 0) { s.tasks[i].sent = true; return; }
  i = index_of(s.alarms, s.na, id); if (i >= 0) s.alarms[i].sent = true;
}
// Same item: title + date + time (tasks); label + time + kind, and the same day for a one-off (reminders).
void TaskMirror::reconcileLocal(FollowFn follow, void* ctx) {
  Impl* m = d(); OsLock l(m->mx); Data& s = m->loc;
  bool changed = false;
  for (int i = 0; i < s.nt; ) {
    const OsTask& a = s.tasks[i]; int j = 0;
    for (; j < m->s.nt; j++) {
      const OsTask& b = m->s.tasks[j];
      if (!strcmp(a.title, b.title) && !strcmp(a.date, b.date) && !strcmp(a.time, b.time)) break;
    }
    if (!a.sent || j == m->s.nt) { i++; continue; }
    if (a.done && !m->s.tasks[j].done && follow) follow("task.done", m->s.tasks[j].id, ctx);
    remove_at(s.tasks, s.nt, i); changed = true;
  }
  for (int i = 0; i < s.na; ) {
    const OsAlarmRec& a = s.alarms[i]; int j = 0;
    for (; j < m->s.na; j++) {
      const OsAlarmRec& b = m->s.alarms[j];
      if (strcmp(a.label, b.label) || strcmp(a.time, b.time) || a.repeat != b.repeat) continue;
      if (a.repeat == OsRepeat::Once && b.nextLocal && a.nextLocal / 86400 != b.nextLocal / 86400) continue;
      break;
    }
    if (!a.sent || j == m->s.na) { i++; continue; }
    if (!a.enabled && m->s.alarms[j].enabled && follow) follow("alarm.off", m->s.alarms[j].id, ctx);
    remove_at(s.alarms, s.na, i); changed = true;
  }
  if (changed) saveLocal();
}
bool TaskMirror::addTask(const char* title, char* idOut) {
  if (!title || !title[0]) return false;
  Impl* m = d();
  {
    OsLock l(m->mx); Data& s = m->loc;
    if (s.nt >= OS_MAX_TASKS) return false;
    OsTask& t = s.tasks[s.nt];
    memset(&t, 0, sizeof t);
    new_id(t.id, sizeof t.id); copy_text(t.title, sizeof t.title, title);
    s.nt++;
    if (!saveLocal()) { s.nt--; return false; }
    if (idOut) os_strlcpy(idOut, VL_ID_MAX, t.id);
  }
  os_events_post(OS_EV_SNAPSHOT_COMMIT, taskCount(), alarmCount());
  return true;
}
bool TaskMirror::addReminder(const char* label, int minuteOfDay, bool daily, char* idOut) {
  const int64_t now = os_time_local_seconds();
  if (!label || !label[0] || !now || minuteOfDay < 0 || minuteOfDay >= 24 * 60) return false;
  Impl* m = d();
  {
    OsLock l(m->mx); Data& s = m->loc;
    if (s.na >= OS_MAX_ALARMS) return false;
    OsAlarmRec& a = s.alarms[s.na];
    memset(&a, 0, sizeof a);
    new_id(a.id, sizeof a.id); copy_text(a.label, sizeof a.label, label);
    snprintf(a.time, sizeof a.time, "%02d:%02d", minuteOfDay / 60, minuteOfDay % 60);
    a.repeat = daily ? OsRepeat::Daily : OsRepeat::Once; a.enabled = true;
    a.nextLocal = next_at(now, minuteOfDay);
    s.na++;
    if (!saveLocal()) { s.na--; return false; }
    if (idOut) os_strlcpy(idOut, VL_ID_MAX, a.id);
  }
  os_events_post(OS_EV_SNAPSHOT_COMMIT, taskCount(), alarmCount());
  return true;
}
void TaskMirror::rollReminders(int64_t now) {
  if (now <= 0) return;
  bool changed = false;
  Impl* m = d();
  {
    OsLock l(m->mx); Data& s = m->loc;
    for (int i = 0; i < s.na; i++) {
      OsAlarmRec& a = s.alarms[i]; int mins = 0;
      // a minute's grace, so the alarm engine has seen (and rung) this occurrence first
      if (a.repeat != OsRepeat::Daily || !a.enabled || now - a.nextLocal < 60 || !os_parse_hhmm(a.time, &mins)) continue;
      a.nextLocal = next_at(now, mins); changed = true;
    }
    if (changed) saveLocal();
  }
  if (changed) os_events_post(OS_EV_SNAPSHOT_COMMIT, taskCount(), alarmCount());
}

// Same JSON shape as a board snapshot, so loading goes through the same validation.
bool TaskMirror::saveLocal() const {
  const Data& s = d()->loc;
  JsonDocument doc(VlPsramAllocator::instance());
  doc["v"] = 1; doc["rev"] = 0;
  JsonArray ta = doc["tasks"].to<JsonArray>();
  for (int i = 0; i < s.nt; i++) {
    JsonObject o = ta.add<JsonObject>();
    o["id"] = s.tasks[i].id; o["title"] = s.tasks[i].title; o["date"] = s.tasks[i].date; o["time"] = s.tasks[i].time; o["done"] = s.tasks[i].done;
  }
  JsonArray aa = doc["alarms"].to<JsonArray>();
  for (int i = 0; i < s.na; i++) {
    const OsAlarmRec& a = s.alarms[i];
    char next[24] = "";
    if (a.nextLocal) { OsLocal t = os_local_from_seconds(a.nextLocal); snprintf(next, sizeof next, "%04d-%02d-%02d %02d:%02d", t.year, t.month, t.day, t.hour, t.minute); }
    JsonObject o = aa.add<JsonObject>();
    o["id"] = a.id; o["label"] = a.label; o["time"] = a.time; o["kind"] = a.repeat == OsRepeat::Daily ? "daily" : "once";
    o["enabled"] = a.enabled; o["next"] = next;
  }
  char* buf = (char*)os_alloc_bulk(VL_SNAPSHOT_MAX);
  if (!buf) return false;
  size_t n = serializeJson(doc, buf, VL_SNAPSHOT_MAX);
  bool ok = n > 0 && n < VL_SNAPSHOT_MAX && os_fs_write_atomic(LOCAL_PATH, buf, n);
  os_free_bulk(buf);
  return ok;
}
void TaskMirror::loadLocal() {
  Impl* me = d();
  char* buf = (char*)os_alloc_bulk(VL_SNAPSHOT_MAX);
  Impl* tmp = (Impl*)os_alloc_bulk(sizeof(Impl));
  if (buf && tmp) {
    int n = os_fs_read(LOCAL_PATH, buf, VL_SNAPSHOT_MAX);
    const bool ok = n > 0 && validateAndParse(buf, (size_t)n, tmp, nullptr, 0);
    if (n > 0 && !ok) os_logf("[mirror] stored watch items invalid, ignoring");
    OsLock l(me->mx);
    if (ok) me->loc = tmp->s; else me->loc.nt = me->loc.na = 0;
  }
  os_free_bulk(buf); os_free_bulk(tmp);
}
bool TaskMirror::applyOpLine(const char* line) {
  JsonDocument doc(VlPsramAllocator::instance());
  if (deserializeJson(doc, line)) return false;
  const char* op = doc["op"] | "";
  const char* id = doc["id"] | "";
  if (!id[0]) return false;
  if (!strcmp(op, "task.done")) return setTaskDone(id, true);
  if (!strcmp(op, "task.undone")) return setTaskDone(id, false);
  if (!strcmp(op, "task.del")) return deleteTask(id);
  if (!strcmp(op, "alarm.on")) return setAlarmEnabled(id, true);
  if (!strcmp(op, "alarm.off")) return setAlarmEnabled(id, false);
  if (!strcmp(op, "alarm.del")) return deleteAlarm(id);
  return false;
}
