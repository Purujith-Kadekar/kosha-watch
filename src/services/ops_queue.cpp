#include "os/ops_queue.h"
#include "os/task_mirror.h"
#include "os/os_storage.h"
#include "os/os_util.h"
#include "os/os_port.h"
#include "os/ventuno_link_json.h"
#include <string.h>
#include <stdio.h>

#define OPS_PATH "ventuno/ops.q"

namespace {
enum class Kind : uint8_t { Bad, Want, Refresh, Voice, Task, Alarm };
struct Parsed { Kind kind; char op[20]; char id[VL_ID_MAX]; };

Parsed parse_op(const char* line) {
  Parsed p{Kind::Bad, "", ""};
  JsonDocument d(VlPsramAllocator::instance());
  if (deserializeJson(d, line)) return p;
  const char* op = d["op"] | "";
  os_strlcpy(p.op, sizeof p.op, op);
  if (!strcmp(op, "want")) { p.kind = Kind::Want; return p; }
  if (!strcmp(op, "widget.refresh")) { p.kind = Kind::Refresh; return p; }
  // ids are strings on the wire; a number is accepted for services that still emit one (voice.delete)
  if (d["id"].is<const char*>()) os_strlcpy(p.id, sizeof p.id, d["id"].as<const char*>());
  else if (d["id"].is<uint32_t>()) snprintf(p.id, sizeof p.id, "%lu", (unsigned long)d["id"].as<uint32_t>());
  if (!p.id[0]) return p;
  if (!strncmp(op, "task.", 5)) p.kind = Kind::Task;
  else if (!strncmp(op, "alarm.", 6)) p.kind = Kind::Alarm;
  else if (!strncmp(op, "voice.", 6)) p.kind = Kind::Voice;
  return p;
}
bool same_target(const Parsed& a, const Parsed& b) {
  if (a.kind != b.kind) return false;
  if (a.kind == Kind::Want || a.kind == Kind::Refresh) return true;
  return !strcmp(a.id, b.id);
}
bool reflected(const Parsed& p, const TaskMirror& m) {
  if (p.kind == Kind::Task) {
    OsTask t;
    if (!m.findTask(p.id, &t)) return true;                 // gone: nothing left to tick
    if (!strcmp(p.op, "task.done")) return t.done;
    if (!strcmp(p.op, "task.undone")) return !t.done;
    return false;                                           // task.del, still there
  }
  OsAlarmRec a;
  if (!m.findAlarm(p.id, &a)) return true;
  if (!strcmp(p.op, "alarm.on")) return a.enabled;
  if (!strcmp(p.op, "alarm.off")) return !a.enabled;
  return false;
}
}

static const size_t OPS_FILE_CAP = OpsQueue::MAX * (VL_OPS_LINE_MAX + 1);

bool OpsQueue::ensure() {
  if (!_l)    _l    = (char (*)[VL_OPS_LINE_MAX + 1])os_alloc_bulk(OPS_FILE_CAP);
  if (!_m)    _m    = (Meta*)os_alloc_bulk(sizeof(Meta) * MAX);
  if (!_file) _file = (char*)os_alloc_bulk(OPS_FILE_CAP);
  return _l && _m && _file;
}
bool OpsQueue::persist() {
  if (!ensure()) return false;
  size_t o = 0;
  for (int i = 0; i < _n; i++) { size_t l = strlen(_l[i]); memcpy(_file + o, _l[i], l); o += l; _file[o++] = '\n'; }
  return os_fs_write_atomic(OPS_PATH, _file, o);
}
void OpsQueue::load() {
  _n = 0;
  if (!ensure()) return;
  int n = os_fs_read(OPS_PATH, _file, OPS_FILE_CAP - 1);
  if (n <= 0) return;
  _file[n] = 0;
  char* save = nullptr;
  for (char* p = strtok_r(_file, "\n", &save); p && _n < MAX; p = strtok_r(nullptr, "\n", &save))
    if (strlen(p) <= VL_OPS_LINE_MAX && p[0] == '{') { strcpy(_l[_n], p); _m[_n] = {0, 0, false, false}; _n++; }
}
void OpsQueue::removeAt(int i) {
  memmove(_l[i], _l[i + 1], sizeof(_l[0]) * (_n - i - 1));
  memmove(&_m[i], &_m[i + 1], sizeof(Meta) * (_n - i - 1));
  _n--;
}
bool OpsQueue::enqueue(const char* line) {
  size_t len = line ? strlen(line) : 0;
  if (len == 0 || len > VL_OPS_LINE_MAX || strchr(line, '\n')) return false;
  if (!ensure()) return false;
  Parsed p = parse_op(line);
  if (p.kind == Kind::Bad) return false;
  for (int i = 0; i < _n; i++)
    if (same_target(p, parse_op(_l[i]))) { removeAt(i); break; }        // supersede
  if (_n >= MAX) removeAt(0);                                           // full: oldest is dropped
  strcpy(_l[_n], line); _m[_n] = {0, 0, false, false}; _n++;
  return persist();
}
int OpsQueue::pending() const {
  int n = 0;
  for (int i = 0; i < _n; i++) if (!strstr(_l[i], "\"want\"") && !strstr(_l[i], "\"widget.refresh\"")) n++;
  return n;
}
int OpsQueue::flush(SendFn send, void* ctx, uint32_t now, int* userOps) {
  int sent = 0, user = 0; bool removed = false;
  for (int i = 0; i < _n; ) {
    if (_m[i].sent) { i++; continue; }
    Parsed p = parse_op(_l[i]);
    if (!send(_l[i], strlen(_l[i]), ctx)) break;
    sent++;
    if (p.kind == Kind::Task || p.kind == Kind::Alarm) {
      _m[i].sent = true; _m[i].lastMs = now;
      if (!_m[i].everSent) { _m[i].everSent = true; _m[i].firstMs = now; }
      user++; i++;
    } else { removeAt(i); removed = true; }
  }
  if (removed) persist();
  if (userOps) *userOps = user;
  return sent;
}
void OpsQueue::markAllUnsent() { for (int i = 0; i < _n; i++) _m[i].sent = false; }
int OpsQueue::reconcile(const TaskMirror& board, uint32_t now) {
  int gaveUp = 0; bool removed = false;
  for (int i = 0; i < _n; ) {
    Parsed p = parse_op(_l[i]);
    if (p.kind != Kind::Task && p.kind != Kind::Alarm) { i++; continue; }
    if (reflected(p, board)) { removeAt(i); removed = true; continue; }
    if (_m[i].everSent) {
      if ((uint32_t)(now - _m[i].firstMs) > VL_OP_GIVEUP_MS) { removeAt(i); removed = true; gaveUp++; continue; }
      if ((uint32_t)(now - _m[i].lastMs) > VL_OP_RESEND_MS) _m[i].sent = false;
    }
    i++;
  }
  if (removed) persist();
  return gaveUp;
}
void OpsQueue::clear() { _n = 0; persist(); }
