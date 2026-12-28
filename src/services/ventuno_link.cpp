#include "os/ventuno_link.h"
#include "os/task_mirror.h"
#include "os/widget_store.h"
#include "os/os_events.h"
#include "os/os_port.h"
#include "os/os_util.h"
#include "os/os_time.h"
#include "os/ventuno_link_json.h"
#include <string.h>
#include <stdio.h>

VentunoLink ventunoLink;
// A full planner is ~60 frames and the board writes without response, so the ring must hold a whole burst (PSRAM).
static const int RING = 96;
static const int RING_RESERVE = 4;              // slots data frames may not use, so connect/disconnect markers always fit
static const uint32_t READY_FALLBACK_MS = 3000; // if the board never writes or reads, start sending anyway
static const uint32_t CONFIRM_DELAY_MS = 2000;  // after sending edits, ask for a snapshot that shows them
static const uint32_t REWANT_MS = 30000;
enum : uint8_t { K_DATA = 1, K_WIDGETS, K_VOICECTL, K_CONN, K_DISC };

bool VentunoLink::begin(VlTransport* t, const char* fw) {
  _t = t;
  os_strlcpy(_fw, sizeof _fw, fw ? fw : "");
  if (!_rmx) _rmx = os_mutex_new();             // before the ring: rx callbacks test _ring, then lock
  if (!_opsMx) _opsMx = os_mutex_new();
  if (!_snap) {
    _snap = new VlReassembler(VL_F_DATA, VL_F_END, VL_SNAPSHOT_MAX);
    _wid  = new VlReassembler(VL_F_WDATA, VL_F_WEND, OS_WIDGETS_MAX_BYTES);
  }
  if (!_snap->init() || !_wid->init()) return false;
  if (!_ring) _ring = (Rx*)os_alloc_bulk(sizeof(Rx) * RING);
  if (!_ring) return false;
  taskMirror.loadFromFlash();
  widgetStore.loadFromFlash();
  {
    OsLock l(_opsMx);
    _ops.load();
    // Boot overlay: ops the board has not confirmed must still be visible after a reboot.
    for (int i = 0; i < _ops.count(); i++) taskMirror.applyOpLine(_ops.at(i));
  }
  _session = _ready = false; _heardBoard = false; _infoRead = false;
  setState(_adv ? OsLinkState::Advertising : OsLinkState::Off);
  return true;
}

void VentunoLink::setAdvertising(bool on) {
  _adv = on;
  if (_state == OsLinkState::Off || _state == OsLinkState::Advertising) setState(on ? OsLinkState::Advertising : OsLinkState::Off);
}
void VentunoLink::setState(OsLinkState s) {
  if (s == _state) return;
  _state = s;
  os_events_post(OS_EV_LINK_STATE, (int32_t)s, 0);
}

// ── BLE host task ──────────────────────────────────────────────────────────────
bool VentunoLink::rxPush(uint8_t kind, const uint8_t* f, size_t n) {
  bool marker = kind == K_CONN || kind == K_DISC;
  if (!_ring) return false;
  if (!marker && (n == 0 || n > VL_MAX_WRITE)) { _rxDropped++; return false; }
  OsLock l(_rmx);
  int freeSlots = (_rh - _rt - 1 + RING) % RING;
  if (freeSlots <= (marker ? 0 : RING_RESERVE)) { _rxDropped++; return false; }   // the transfer fails validation; the board retries
  _ring[_rt].kind = kind; _ring[_rt].len = (uint8_t)n; if (n) memcpy(_ring[_rt].d, f, n);
  _rt = (_rt + 1) % RING;
  return true;
}
bool VentunoLink::rxPop(Rx* out) {
  OsLock l(_rmx);
  if (_rh == _rt) return false;
  *out = _ring[_rh]; _rh = (_rh + 1) % RING; return true;
}
void VentunoLink::rxData(const uint8_t* f, size_t n)    { rxPush(K_DATA, f, n); }
void VentunoLink::rxWidgets(const uint8_t* f, size_t n) { rxPush(K_WIDGETS, f, n); }
void VentunoLink::rxVoiceCtl(const uint8_t* f, size_t n){ rxPush(K_VOICECTL, f, n); }
void VentunoLink::onConnected()    { rxPush(K_CONN, nullptr, 0); }
void VentunoLink::onDisconnected() { rxPush(K_DISC, nullptr, 0); }

// ── loop task ──────────────────────────────────────────────────────────────────
void VentunoLink::sendAck(bool ok) {
  uint8_t f[VL_ACK_LEN];
  size_t n = vl_build_ack(f, sizeof f, ok, _ackRev, _ackTasks, _ackAlarms);
  _lastOk = ok;
  if (_t) _t->notifyAck(f, n);
}

// The protocol reports a bad widget push on the ACK characteristic too. PING keeps reporting the SNAPSHOT result.
void VentunoLink::nakWidgets() { bool keep = _lastOk; sendAck(false); _lastOk = keep; }

// Runs inside the mirror lock right after the swap, with _opsMx already held: drop what the board now shows,
// then lay the still-unconfirmed edits back over its state so nothing flickers back.
void VentunoLink::overlayCb(void* ctx) {
  VentunoLink* s = (VentunoLink*)ctx;
  s->_ackRev = taskMirror.rev(); s->_ackTasks = (uint16_t)taskMirror.boardTaskCount(); s->_ackAlarms = (uint16_t)taskMirror.boardAlarmCount();
  s->_nRefused += s->_ops.reconcile(taskMirror, os_millis());
  taskMirror.reconcileLocal(followCb, s);
  for (int i = 0; i < s->_ops.count(); i++) taskMirror.applyOpLine(s->_ops.at(i));
}

// A watch item the board has just taken over was ticked / switched off here meanwhile (runs with _opsMx held).
void VentunoLink::followCb(const char* op, const char* boardId, void* ctx) {
  char line[64 + VL_ID_MAX];
  snprintf(line, sizeof line, "{\"op\":\"%s\",\"id\":\"%s\"}", op, boardId);
  ((VentunoLink*)ctx)->_ops.enqueue(line);
}

void VentunoLink::commitSnapshot() {
  char why[24] = "";
  OsCommit c;
  { OsLock l(_opsMx); c = taskMirror.commit((const char*)_snap->data(), _snap->length(), why, sizeof why, overlayCb, this); }
  if (c == OsCommit::Ok) { _nSnap++; _lastSnapReject = VlReject::None; sendAck(true); }
  else { os_logf("[link] snapshot refused: %s", why); sendAck(false); }
  _sentWant = true; _wantOnConnect = false; _lastWantMs = os_millis();
}

void VentunoLink::handleFrame(const Rx& r) {
  uint32_t now = os_millis();
  if (r.kind == K_CONN) { startSession(); return; }
  if (r.kind == K_DISC) {
    _snap->reset(); _wid->reset();                       // a half-received transfer must not survive a disconnect
    _session = _ready = false; _heardBoard = false; _infoRead = false;
    setState(_adv ? OsLinkState::Advertising : OsLinkState::Off);
    return;
  }
  _heardBoard = true;
  if (r.kind == K_DATA) {
    if (r.d[0] == VL_F_PING) { sendAck(_lastOk); _addsDue = true; return; }
    VlResult res = _snap->feed(r.d, r.len, now);
    if (res == VlResult::Complete) { commitSnapshot(); setState(OsLinkState::Idle); }
    else if (res == VlResult::Rejected) {
      _lastSnapReject = _snap->lastReject();
      os_logf("[link] snapshot rejected: %s", vl_reject_name(_lastSnapReject));
      sendAck(false);                                   // ACK ok=0 + the old snapshot stays (hard rule)
      setState(OsLinkState::Idle);
    } else setState(OsLinkState::Syncing);
  } else if (r.kind == K_WIDGETS) {
    VlResult res = _wid->feed(r.d, r.len, now);
    if (res == VlResult::Complete) {
      char why[24] = "";
      if (!widgetStore.commit((const char*)_wid->data(), _wid->length(), why, sizeof why)) { os_logf("[link] widgets refused: %s", why); nakWidgets(); }
      else { bool keep = _lastOk; sendAck(true); _lastOk = keep; }   // PING keeps reporting the SNAPSHOT result
    } else if (res == VlResult::Rejected) { os_logf("[link] widgets rejected: %s", vl_reject_name(_wid->lastReject())); nakWidgets(); }
  } else if (r.kind == K_VOICECTL) {
    bool ok; uint32_t id;
    if (vl_parse_vack(r.d, r.len, &ok, &id)) { _vackOk = ok; _vackId = id; _vack = true; }
  }
}

bool VentunoLink::takeVoiceAck(bool* ok, uint32_t* id) {
  if (!_vack) return false;
  *ok = _vackOk; *id = _vackId; _vack = false; return true;
}
bool VentunoLink::takeVoiceAck(bool* ok, uint16_t* id) {
  uint32_t full; if (!takeVoiceAck(ok, &full)) return false;
  *id = (uint16_t)full; return true;
}

void VentunoLink::startSession() {
  // called for the link coming up and again once it is encrypted: both (re)arm the same work
  _session = true; _ready = false; _timing = false;          // what the board already did (write, INFO read) still counts
  _sentRefresh = false; _sentWant = false;
  _addsDue = true;
  _ackRev = taskMirror.rev(); _ackTasks = (uint16_t)taskMirror.boardTaskCount(); _ackAlarms = (uint16_t)taskMirror.boardAlarmCount();
  _wantOnConnect = !taskMirror.everSynced();
  { OsLock l(_opsMx); _ops.markAllUnsent(); }
  setState(OsLinkState::Syncing);
}

bool VentunoLink::sendOpLine(const char* line, size_t len, void* ctx) {
  VentunoLink* s = (VentunoLink*)ctx;
  if (!s->_t || !s->_t->connected() || len > VL_OPS_LINE_MAX) return false;
  uint8_t buf[VL_OPS_LINE_MAX + 2];
  memcpy(buf, line, len); buf[len] = '\n';
  if (!s->_t->notifyOps(buf, len + 1)) return false;
  if (strstr(line, "widget.refresh")) s->_sentRefresh = true;
  if (strstr(line, "\"want\"")) { s->_sentWant = true; s->_lastWantMs = os_millis(); }
  return true;
}
void VentunoLink::sendTransient(const char* line) { sendOpLine(line, strlen(line), this); }

// task.add / alarm.add. "next" repeats date + time, so it is left out when the line would pass VL_OPS_LINE_MAX.
// A title full of quotes can still pass it (JSON escaping): add ops may use up to VL_OPS_ADD_MAX.
bool VentunoLink::sendAdd(bool isTask, int i, bool bootstrap) {
  if (!_t || !_t->connected()) return false;
  OsTask t; OsAlarmRec a;
  const int idx = i;                            // watch items come first in the merged view
  if (isTask ? !taskMirror.taskAt(idx, &t) : !taskMirror.alarmAt(idx, &a)) return true;
  char date[11] = "", next[20] = "";
  if (!isTask && a.nextLocal) {
    OsLocal l = os_local_from_seconds(a.nextLocal);
    snprintf(date, sizeof date, "%04d-%02d-%02d", l.year, l.month, l.day);
    snprintf(next, sizeof next, "%sT%02d:%02d", date, l.hour, l.minute);
  }
  JsonDocument doc(VlPsramAllocator::instance());
  doc["op"] = isTask ? "task.add" : "alarm.add";
  doc["id"] = isTask ? t.id : a.id;
  if (isTask) { doc["title"] = t.title; doc["date"] = t.date; doc["time"] = t.time; }
  else {
    doc["label"] = a.label; doc["time"] = a.time; doc["date"] = date;
    doc["kind"] = a.repeat == OsRepeat::Daily ? "daily" : "once"; doc["enabled"] = a.enabled;
    if (next[0]) doc["next"] = next;
  }
  if (bootstrap) doc["bootstrap"] = true;
  if (measureJson(doc) > VL_OPS_LINE_MAX) doc.remove("next");
  uint8_t buf[VL_OPS_ADD_MAX + 2];
  const size_t n = measureJson(doc);
  if (n > VL_OPS_ADD_MAX) return true;          // cannot happen with 47-byte titles; never loop on it
  serializeJson(doc, (char*)buf, sizeof buf); buf[n] = '\n';
  if (!_t->notifyOps(buf, n + 1)) return false;
  taskMirror.markSent(isTask ? t.id : a.id);
  _confirmDue = true; _confirmAt = os_millis() + CONFIRM_DELAY_MS;   // ask for a snapshot that shows it
  return true;
}
void VentunoLink::sendAllAdds() {
  OsLock l(_opsMx);
  for (int i = 0; i < taskMirror.localTaskCount(); i++) if (!sendAdd(true, i, true)) return;
  for (int i = 0; i < taskMirror.localAlarmCount(); i++) if (!sendAdd(false, i, true)) return;
  _addsDue = false;
}
bool VentunoLink::addTask(const char* title) {
  char id[VL_ID_MAX];
  if (!taskMirror.addTask(title, id)) return false;
  if (_opsMx && _ready) { OsLock l(_opsMx); if (!sendAdd(true, taskMirror.localTaskCount() - 1, false)) _addsDue = true; }
  return true;
}
bool VentunoLink::addReminder(const char* label, int minuteOfDay, bool daily) {
  char id[VL_ID_MAX];
  if (!taskMirror.addReminder(label, minuteOfDay, daily, id)) return false;
  if (_opsMx && _ready) { OsLock l(_opsMx); if (!sendAdd(false, taskMirror.localAlarmCount() - 1, false)) _addsDue = true; }
  return true;
}

void VentunoLink::flushOps() {
  if (!_ready || !_t || !_t->connected()) return;
  OsLock l(_opsMx);
  int user = 0;
  if (_ops.count()) _ops.flush(sendOpLine, this, os_millis(), &user);
  if (user) { _confirmDue = true; _confirmAt = os_millis() + CONFIRM_DELAY_MS; }
}

bool VentunoLink::op(const char* line) {
  bool ok;
  { OsLock l(_opsMx); ok = _ops.enqueue(line); }
  if (ok) flushOps();
  return ok;
}
void VentunoLink::requestResync()  { op("{\"op\":\"want\",\"id\":\"\"}"); }
void VentunoLink::requestWidgets() { op("{\"op\":\"widget.refresh\",\"id\":\"\"}"); }

bool VentunoLink::userAction(const char* opName, const char* id) {
  if (!id || !id[0] || !_opsMx) return false;
  char line[64 + VL_ID_MAX];
  snprintf(line, sizeof line, "{\"op\":\"%s\",\"id\":\"%s\"}", opName, id);
  if (TaskMirror::isLocal(id)) {                       // made on the watch: the board has never heard of it
    if (!taskMirror.applyOpLine(line)) return false;
    os_events_post(OS_EV_SNAPSHOT_COMMIT, taskMirror.taskCount(), taskMirror.alarmCount());
    return true;
  }
  {
    OsLock l(_opsMx);                                   // apply + queue as one step, so a commit cannot land between
    if (!taskMirror.applyOpLine(line)) return false;
    _ops.enqueue(line);
  }
  flushOps();
  os_events_post(OS_EV_SNAPSHOT_COMMIT, taskMirror.taskCount(), taskMirror.alarmCount());   // every view refreshes
  return true;
}
bool VentunoLink::setTaskDone(const char* id, bool done)   { return userAction(done ? "task.done" : "task.undone", id); }
bool VentunoLink::deleteTask(const char* id)               { return userAction("task.del", id); }
bool VentunoLink::setAlarmEnabled(const char* id, bool on) { return userAction(on ? "alarm.on" : "alarm.off", id); }
bool VentunoLink::deleteAlarm(const char* id)              { return userAction("alarm.del", id); }

int VentunoLink::pendingChanges() const {
  if (!_opsMx) return 0;
  OsLock l(_opsMx); return _ops.pending();
}
void VentunoLink::glance(OsTasksGlance* g) const {
  memset(g, 0, sizeof *g);
  g->synced = taskMirror.hasData();
  g->pending = taskMirror.pendingTasks();
  g->waiting = pendingChanges();
  OsTask t;
  for (int i = 0; i < taskMirror.taskCount() && g->count < 3; i++) {
    if (!taskMirror.taskAt(i, &t) || t.done) continue;
    os_strlcpy(g->top[g->count].id, VL_ID_MAX, t.id);
    os_strlcpy(g->top[g->count].title, OS_TITLE_MAX, t.title);
    os_strlcpy(g->top[g->count].time, 6, t.time);
    g->count++;
  }
  OsAlarmRec a;
  for (int i = 0; i < taskMirror.alarmCount(); i++) {
    if (!taskMirror.alarmAt(i, &a) || !a.enabled || a.nextLocal <= 0) continue;
    if (!g->haveAlarm || a.nextLocal < g->alarmNext) { g->haveAlarm = true; g->alarmNext = a.nextLocal; os_strlcpy(g->alarmLabel, OS_TITLE_MAX, a.label); }
  }
}

int VentunoLink::infoJson(char* out, size_t cap) const {
  _infoRead = true;
  return snprintf(out, cap, "{\"name\":\"" OS_CFG_BLE_NAME_STR "\",\"fw\":\"%s\",\"rev\":%lu,\"tasks\":%d,\"alarms\":%d,\"bytes\":%lu,\"crc\":%lu}",
                  _fw, (unsigned long)taskMirror.rev(), taskMirror.boardTaskCount(), taskMirror.boardAlarmCount(), (unsigned long)taskMirror.snapshotBytes(), (unsigned long)taskMirror.snapshotCrc());
}

void VentunoLink::service() {
  if (!_ring) return;
  Rx r; int budget = 32;                                 // bounded per call: the loop task must stay responsive
  while (budget-- && rxPop(&r)) handleFrame(r);
  if (_snap->tick(os_millis()) == VlResult::Rejected) { _lastSnapReject = _snap->lastReject(); sendAck(false); }
  if (_wid->tick(os_millis()) == VlResult::Rejected) nakWidgets();

  uint32_t now = os_millis();
  if (!connected()) { _ready = false; _timing = false; return; }
  if (!_session) startSession();
  if (!_ready) {
    if (!_timing) { _timing = true; _readyFrom = now; }
    if (_heardBoard || _infoRead || (uint32_t)(now - _readyFrom) >= READY_FALLBACK_MS) _ready = true;
  }
  if (_ready) {
    if ((uint32_t)(now - _lastFlushTry) > 200) {
      _lastFlushTry = now;
      flushOps();
      if (_addsDue) sendAllAdds();
      // One refresh per session, not persisted: the board's widgets are only worth asking for while it is here.
      if (!_sentRefresh) sendTransient("{\"op\":\"widget.refresh\",\"id\":\"\"}");
      if (_wantOnConnect && !_sentWant) sendTransient("{\"op\":\"want\",\"id\":\"\"}");
      bool due = _confirmDue && (int32_t)(now - _confirmAt) >= 0;
      if (due || (pendingChanges() && (uint32_t)(now - _lastWantMs) > REWANT_MS)) { _confirmDue = false; sendTransient("{\"op\":\"want\",\"id\":\"\"}"); }
    }
  }
  if (_state == OsLinkState::Syncing && !_snap->inProgress() && !_wid->inProgress() && taskMirror.everSynced())
    setState(OsLinkState::Idle);
}
