#pragma once
// ═══════════════════════════════════════════════════════════════════════════════
//  task_mirror.h — the watch's copy of the board's planner (tasks + alarms).
//  The BOARD is authoritative. This class:
//    * validates a snapshot completely BEFORE replacing anything (validate-before-commit),
//    * persists the last-good snapshot atomically (/ventuno/snapshot.json),
//    * lets the link re-apply not-yet-confirmed local ops inside the same lock as the swap, so the UI never sees a
//      tick flicker back,
//    * is safe to read from the UI task while the worker task commits (mutex + copy-out accessors).
//  Field names and shapes: WATCH_PROTOCOL_V1.md §3. Ids are the board's STRINGS.
// ═══════════════════════════════════════════════════════════════════════════════
#include <stdint.h>
#include <stddef.h>
#include "os/os_config.h"
#include "os/ventuno_proto.h"

enum class OsRepeat : uint8_t { Once = 0, Daily, Weekly, Other };   // Other: a kind this firmware does not know

struct OsTask {
  char id[VL_ID_MAX];
  char title[OS_TITLE_MAX];
  char date[11];            // "YYYY-MM-DD" or ""
  char time[6];             // "HH:MM" or ""
  bool done;
};
struct OsAlarmRec {
  char id[VL_ID_MAX];
  char label[OS_TITLE_MAX];
  char time[6];             // "HH:MM"
  OsRepeat repeat;          // snapshot field "kind"
  bool enabled;
  int64_t nextLocal;        // local seconds of the next ring (board-computed), 0 = none
};

enum class OsCommit : uint8_t { Ok, ParseError, Invalid, StorageError };

class TaskMirror {
public:
  typedef void (*OverlayFn)(void* ctx);                               // runs under the mirror lock, right after the swap
  bool     loadFromFlash();                                           // last-good state; false if none/corrupt (starts empty)
  OsCommit commit(const char* json, size_t len, char* why, size_t whyCap,   // validate -> persist -> swap; on failure old state stays
                  OverlayFn overlay = nullptr, void* ctx = nullptr);
  int      taskCount() const;
  int      alarmCount() const;
  bool     taskAt(int i, OsTask* out) const;
  bool     alarmAt(int i, OsAlarmRec* out) const;
  bool     findTask(const char* id, OsTask* out) const;
  bool     findAlarm(const char* id, OsAlarmRec* out) const;
  uint32_t rev() const;
  bool     everSynced() const;
  uint32_t snapshotBytes() const;                                     // size of the stored payload (INFO "bytes")
  // local (optimistic) edits — the caller also queues the matching op. Return false if the id is unknown.
  bool     setTaskDone(const char* id, bool done);
  bool     deleteTask(const char* id);
  bool     setAlarmEnabled(const char* id, bool on);
  bool     deleteAlarm(const char* id);
  // ---- items created on the watch ----
  // Kept apart from the board's planner (the protocol has no "add"), merged into every accessor above. Board
  // snapshots never touch them and no op is sent for them.
  static bool isLocal(const char* id) { return id && id[0] == 'w' && id[1] == '~'; }
  bool     addTask(const char* title);
  bool     addReminder(const char* label, int minuteOfDay, bool daily);   // false: clock not set, full or not saved
  void     rollReminders(int64_t nowLocal);                               // daily ones move on once their time has passed
  bool     hasData() const;                                               // synced, or something was added here
  int      boardTaskCount() const;
  int      boardAlarmCount() const;
  // apply one queued op line (JSON) — used for the boot-time overlay and for user actions
  bool     applyOpLine(const char* line);
  int  pendingTasks() const;                                          // not-done count (for the glance widget)
private:
  struct Impl; mutable Impl* _d = nullptr;
  Impl* d() const;                                                    // allocated on first use, in PSRAM
  void loadLocal();
  bool saveLocal() const;                                             // mirror lock held
  static bool validateAndParse(const char* json, size_t len, struct Impl* into, char* why, size_t whyCap);
};
extern TaskMirror taskMirror;
