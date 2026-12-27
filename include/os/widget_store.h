#pragma once
// widget_store.h — board-pushed widget data (weather, next task, focus stats, counts). Validate-then-commit,
// last-good persisted at /ventuno/widgets.json, and a TTL so stale weather is NEVER shown as current.
#include <stdint.h>
#include <stddef.h>
#include "os/os_config.h"

enum class OsWeatherState : uint8_t { Unavailable, Fresh, Stale };

struct OsWidgets {
  bool     have = false;
  uint32_t rev = 0;
  uint32_t seq = 0;                             // counts commits since boot (rev only changes when the cloud data does)
  int64_t  boardClockLocal = 0;                 // board's "clock" in WATCH-local seconds; 0 = absent or loaded from flash
  struct { bool ok = false; char city[24] = ""; float tempC = 0; int humidity = 0; int windKmh = 0; char condition[24] = ""; int64_t atLocal = 0; } weather;
  struct { bool have = false; char title[OS_TITLE_MAX] = ""; char time[6] = ""; char date[11] = ""; } next;
  struct { bool have = false; int events = 0, offTask = 0, focusPct = 0; } focus;
  struct { bool have = false; int tasks = 0, done = 0; } counts;
};

class WidgetStore {
public:
  WidgetStore();
  bool loadFromFlash();
  bool commit(const char* json, size_t len, char* why, size_t whyCap);        // false = rejected, old data kept
  OsWidgets get() const;                                                       // copy
  // Fresh: ok && age <= TTL.  Stale: ok but older than the TTL (or "at" unparseable while the clock is valid).
  // Unavailable: never received, ok=false, or required field missing.
  OsWeatherState weatherState(int64_t nowLocal) const;
private:
  struct Impl; Impl* d;
};
extern WidgetStore widgetStore;
