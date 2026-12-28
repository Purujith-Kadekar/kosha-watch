#pragma once
// ═══════════════════════════════════════════════════════════════════════════════
//  ventuno_link.h — the OS's companion service. Transport-agnostic: the NimBLE binding (device) and the
//  board simulator (host tests) both implement VlTransport.
//
//  Threads:  rx*() / onConnected() / onDisconnected()  — BLE host task: only copy bytes into a ring, no parsing.
//            service()                                  — the Arduino loop task: CRC, JSON, flash, ACKs, ops flush.
//            actions, glance(), op()                    — any task except the BLE host task (ops are mutex guarded).
//            everything the UI needs arrives as OsEvents (posted from service(), delivered on the UI task).
// ═══════════════════════════════════════════════════════════════════════════════
#include <stdint.h>
#include <stddef.h>
#include "os/os_config.h"
#include "os/ventuno_proto.h"
#include "os/ventuno_frames.h"
#include "os/ops_queue.h"

enum class OsLinkState : uint8_t { Off = 0, Advertising, Syncing, Idle, Uploading };

struct VlTransport {
  virtual ~VlTransport() {}
  virtual bool connected() = 0;
  virtual bool notifyAck(const uint8_t* d, size_t n) = 0;
  virtual bool notifyOps(const uint8_t* d, size_t n) = 0;
  virtual bool notifyVoice(const uint8_t* d, size_t n) = 0;     // false = stack congested, retry later
};

// Data for the Tasks glance widget.
struct OsTasksGlance {
  bool synced;                     // false: never received a snapshot (show a placeholder)
  int  pending;                    // tasks not done
  int  waiting;                    // changes made on the watch that the board has not confirmed yet
  int  count;                      // entries in top[]
  struct { char id[VL_ID_MAX]; char title[OS_TITLE_MAX]; char time[6]; } top[3];   // first open tasks, board order
  bool haveAlarm; char alarmLabel[OS_TITLE_MAX]; int64_t alarmNext;                 // next enabled alarm, local seconds
};

class VentunoLink {
public:
  bool begin(VlTransport* t, const char* fwVersion);
  void setAdvertising(bool on);                                  // runtime tells us when the radio advertises
  // ---- BLE host task ----
  void rxData(const uint8_t* f, size_t n);
  void rxWidgets(const uint8_t* f, size_t n);
  void rxVoiceCtl(const uint8_t* f, size_t n);
  void onConnected();
  void onDisconnected();
  // ---- loop task ----
  void service();
  // ---- apps (UI task) ----
  bool op(const char* jsonLine);                                 // queue a watch->board op; flushed as soon as connected
  // Local action + op in one step. false = unknown id. Use these for ticks from the Tasks app or a widget.
  bool setTaskDone(const char* id, bool done);
  bool deleteTask(const char* id);
  bool setAlarmEnabled(const char* id, bool on);
  bool deleteAlarm(const char* id);
  // Create on the watch and offer it to the board at once (or on the next link).
  bool addTask(const char* title);
  bool addReminder(const char* label, int minuteOfDay, bool daily);
  void glance(OsTasksGlance* out) const;
  int  pendingChanges() const;                                   // unconfirmed watch edits
  uint32_t refusedChanges() const { return _nRefused; }          // given up on: the board never reflected them
  void requestResync();                                          // {"op":"want"}
  void requestWidgets();                                         // {"op":"widget.refresh"}
  OsLinkState state() const { return _state; }
  bool connected() const { return _t && _t->connected(); }
  int  infoJson(char* out, size_t cap) const;                    // INFO characteristic payload
  // voice upload path (used by VoiceNotes)
  bool sendVoiceFrame(const uint8_t* f, size_t n) { return _t && _t->notifyVoice(f, n); }
  bool takeVoiceAck(bool* ok, uint32_t* id);                     // true once per VACK received
  bool takeVoiceAck(bool* ok, uint16_t* id);                     // LEGACY (low 16 bits), until voice_notes.cpp moves over
  uint32_t statSnapshots() const { return _nSnap; }
  uint32_t statRejects() const { return _snap ? _snap->rejects() : 0; }
  uint32_t statRxDropped() const { return _rxDropped; }
  const OpsQueue& ops() const { return _ops; }
  VlReject lastSnapshotReject() const { return _lastSnapReject; }
private:
  struct Rx { uint8_t kind; uint8_t len; uint8_t d[VL_MAX_WRITE]; };
  bool rxPush(uint8_t kind, const uint8_t* f, size_t n);
  bool rxPop(Rx* out);
  void handleFrame(const Rx& r);
  void commitSnapshot();
  void sendAck(bool ok);
  void nakWidgets();
  void setState(OsLinkState s);
  void startSession();
  void flushOps();
  void sendTransient(const char* line);
  bool userAction(const char* op, const char* id);
  bool sendAdd(bool isTask, int i, bool bootstrap);              // i-th watch-made item; false = try again later
  void sendAllAdds();
  static void followCb(const char* op, const char* boardId, void* ctx);
  static bool sendOpLine(const char* line, size_t len, void* ctx);
  static void overlayCb(void* ctx);

  VlTransport* _t = nullptr;
  VlReassembler* _snap = nullptr;
  VlReassembler* _wid = nullptr;
  OpsQueue _ops;
  struct OsMutex* _opsMx = nullptr;          // lock order: _opsMx, then the task mirror's lock. Never the reverse.
  OsLinkState _state = OsLinkState::Off;
  bool _adv = false;
  char _fw[16] = "";
  uint32_t _nSnap = 0, _rxDropped = 0, _nRefused = 0;
  VlReject _lastSnapReject = VlReject::None;
  // RX ring (allocated in begin())
  Rx* _ring = nullptr; int _rh = 0, _rt = 0; struct OsMutex* _rmx = nullptr;
  volatile bool _vack = false; bool _vackOk = false; uint32_t _vackId = 0;
  // session
  bool _session = false, _ready = false, _timing = false, _sentRefresh = false, _sentWant = false, _wantOnConnect = false, _confirmDue = false;
  volatile bool _addsDue = false;             // watch-made items still to be offered in this session / after a PING
  volatile bool _heardBoard = false;          // the board wrote something or read INFO: it is listening
  mutable volatile bool _infoRead = false;
  bool _lastOk = true;
  uint32_t _readyFrom = 0, _lastFlushTry = 0, _confirmAt = 0, _lastWantMs = 0;
  // ACK fields captured at commit, before local edits are laid over the snapshot
  uint32_t _ackRev = 0; uint16_t _ackTasks = 0, _ackAlarms = 0;
};
extern VentunoLink ventunoLink;
