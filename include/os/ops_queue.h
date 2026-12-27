#pragma once
// ops_queue.h — watch -> board operations (JSON lines), persisted so they survive disconnects and reboots.
//
// The protocol has no op acknowledgement: a task/alarm op is only known to be applied when a later snapshot shows
// its effect. So task.* and alarm.* ops STAY queued after they are sent, until reconcile() sees them reflected.
// Fire-and-forget ops (want, widget.refresh, voice.delete) leave the queue once sent.
// Not thread-safe by itself: VentunoLink holds its own lock around every call.
#include <stddef.h>
#include <stdint.h>
#include "os/ventuno_proto.h"

#define VL_OP_RESEND_MS   30000u             // a sent but unreflected op is sent again after this long
#define VL_OP_GIVEUP_MS   (5u * 60000u)      // ... and dropped (the board wins) after this long

class TaskMirror;

class OpsQueue {
public:
  static const int MAX = 64;
  void load();
  // Queue one op line (no trailing newline, <= VL_OPS_LINE_MAX). Coalescing: a newer op on the same target
  // (task:<id>, alarm:<id>) replaces the older one; "want" and "widget.refresh" are never queued twice.
  bool enqueue(const char* line);
  int  count() const { return _n; }
  int  pending() const;                      // user changes not yet confirmed (excludes want / widget.refresh)
  const char* at(int i) const { return (i >= 0 && i < _n) ? _l[i] : nullptr; }
  // Sends unsent ops oldest-first through `send`; stops at the first failure. Returns how many were sent;
  // *userOps counts the task./alarm. ones among them.
  typedef bool (*SendFn)(const char* line, size_t len, void* ctx);
  int  flush(SendFn send, void* ctx, uint32_t nowMs, int* userOps = nullptr);
  void markAllUnsent();                      // new connection: send everything unconfirmed again
  // Call with the RAW snapshot state in `board` (before the local overlay). Drops confirmed and expired ops.
  // Returns how many were given up on without being confirmed.
  int  reconcile(const TaskMirror& board, uint32_t nowMs);
  void clear();
private:
  struct Meta { uint32_t firstMs, lastMs; bool sent, everSent; };
  void removeAt(int i);
  bool persist();
  bool ensure();                                  // allocates the line table + file buffer in PSRAM
  char (*_l)[VL_OPS_LINE_MAX + 1] = nullptr;
  Meta* _m = nullptr;
  char* _file = nullptr;
  int _n = 0;
};
