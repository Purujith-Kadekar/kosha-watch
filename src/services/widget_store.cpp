#include "os/widget_store.h"
#include "os/os_port.h"
#include "os/os_storage.h"
#include "os/os_time.h"
#include "os/os_util.h"
#include "os/os_events.h"
#include "os/ventuno_link_json.h"
#include <string.h>
#include <math.h>

#define WIDGETS_PATH "ventuno/widgets.json"
struct WidgetStore::Impl { OsMutex* mx = os_mutex_new(); OsWidgets w; };
WidgetStore widgetStore;
WidgetStore::WidgetStore() : d(new Impl()) {}

// "2026-12-03T20:35:00+0530" (also +05:30, Z, or no offset) -> seconds in the watch's local time. 0 = unusable.
static int64_t parse_clock(const char* s) {
  char base[24]; size_t n = strlen(s), cut = n;
  for (size_t i = 11; i < n; i++) if (s[i] == '+' || s[i] == '-' || s[i] == 'Z') { cut = i; break; }
  if (cut >= sizeof base) return 0;
  memcpy(base, s, cut); base[cut] = 0;
  int64_t t; if (!os_parse_local_datetime(base, &t)) return 0;
  if (cut == n) return t;
  int offMin = 0;
  if (s[cut] != 'Z') {
    const char* p = s + cut + 1; char dg[4]; int k = 0;
    for (; *p && k < 4; p++) { if (*p == ':') continue; if (*p < '0' || *p > '9') return 0; dg[k++] = (char)(*p - '0'); }
    if (k != 4 || *p) return 0;
    offMin = (dg[0] * 10 + dg[1]) * 60 + dg[2] * 10 + dg[3];
    if (offMin > 14 * 60) return 0;
    if (s[cut] == '-') offMin = -offMin;
  }
  return t + (int64_t)(os_time_tz_minutes() - offMin) * 60;
}

static bool parse(const char* json, size_t len, OsWidgets* w, char* why, size_t whyCap) {
  auto bad = [&](const char* m) { if (why) os_strlcpy(why, whyCap, m); return false; };
  JsonDocument doc(VlPsramAllocator::instance());
  if (deserializeJson(doc, json, len)) return bad("json");
  if (!doc["rev"].is<uint32_t>()) return bad("rev");
  OsWidgets o; o.have = true; o.rev = doc["rev"].as<uint32_t>();
  if (doc["clock"].is<const char*>()) o.boardClockLocal = parse_clock(doc["clock"].as<const char*>());
  JsonObject wx = doc["weather"].as<JsonObject>();
  if (!wx.isNull()) {
    // Missing/!ok => placeholder. Every required field must be present and sane, otherwise the whole card is "unavailable":
    // a half-filled weather card is worse than none.
    bool ok = wx["ok"] | false;
    if (ok) {
      if (!wx["temp_c"].is<float>() || !wx["condition"].is<const char*>() || !wx["city"].is<const char*>() || !wx["at"].is<const char*>()) ok = false;
      else {
        float t = wx["temp_c"].as<float>();
        if (t < -90 || t > 70) ok = false;
        int64_t at = 0;
        if (!os_parse_local_datetime(wx["at"], &at)) ok = false; else o.weather.atLocal = at;
        o.weather.tempC = t;
        os_strlcpy(o.weather.city, sizeof o.weather.city, wx["city"]);
        os_strlcpy(o.weather.condition, sizeof o.weather.condition, wx["condition"]);
        o.weather.humidity = (int)lroundf(wx["humidity"] | 0.0f); o.weather.windKmh = (int)lroundf(wx["wind_kmh"] | 0.0f);   // the board sends floats
      }
    }
    o.weather.ok = ok;
  }
  JsonObject nx = doc["next"].as<JsonObject>();
  if (!nx.isNull() && nx["title"].is<const char*>()) {
    o.next.have = true;
    os_strlcpy(o.next.title, sizeof o.next.title, nx["title"]);
    os_strlcpy(o.next.time, sizeof o.next.time, nx["time"] | "");
    os_strlcpy(o.next.date, sizeof o.next.date, nx["date"] | "");
  }
  JsonObject fc = doc["focus"].as<JsonObject>();
  if (!fc.isNull() && fc["focus_pct"].is<float>()) {
    float p = fc["focus_pct"].as<float>();
    if (p >= 0 && p <= 100) {                         // out of range: drop this card only, keep the rest
      o.focus.have = true; o.focus.focusPct = (int)lroundf(p); o.focus.events = fc["events"] | 0; o.focus.offTask = fc["off_task"] | 0;
    }
  }
  JsonObject ct = doc["counts"].as<JsonObject>();
  if (!ct.isNull() && ct["tasks"].is<int>()) { o.counts.have = true; o.counts.tasks = ct["tasks"]; o.counts.done = ct["done"] | 0; }
  *w = o; return true;
}

bool WidgetStore::loadFromFlash() {
  static char* buf = (char*)os_alloc_bulk(OS_WIDGETS_MAX_BYTES);   // PSRAM
  if (!buf) return false;
  int n = os_fs_read(WIDGETS_PATH, buf, OS_WIDGETS_MAX_BYTES);
  if (n <= 0) return false;
  OsWidgets w;
  if (!parse(buf, (size_t)n, &w, nullptr, 0)) return false;
  w.boardClockLocal = 0;                      // a stored "clock" is stale: it must never set the RTC at boot
  OsLock l(d->mx); w.seq = d->w.seq; d->w = w; return true;
}
bool WidgetStore::commit(const char* json, size_t len, char* why, size_t whyCap) {
  OsWidgets w;
  if (!parse(json, len, &w, why, whyCap)) return false;
  if (!os_fs_write_atomic(WIDGETS_PATH, json, len)) { if (why) os_strlcpy(why, whyCap, "storage"); return false; }
  { OsLock l(d->mx); w.seq = d->w.seq + 1; d->w = w; }
  os_events_post(OS_EV_WIDGETS_COMMIT, (int32_t)w.rev, 0);
  return true;
}
OsWidgets WidgetStore::get() const { OsLock l(d->mx); return d->w; }
OsWeatherState WidgetStore::weatherState(int64_t nowLocal) const {
  OsLock l(d->mx);
  if (!d->w.have || !d->w.weather.ok) return OsWeatherState::Unavailable;
  if (nowLocal <= 0) return OsWeatherState::Fresh;          // RTC unset: cannot judge age; the board only pushes fresh data
  int64_t age = nowLocal - d->w.weather.atLocal;
  if (age < -600) return OsWeatherState::Stale;             // "at" far in the future = board clock wrong; do not trust
  return age <= OS_CFG_WEATHER_TTL_S ? OsWeatherState::Fresh : OsWeatherState::Stale;
}
