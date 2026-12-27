#include "os/os_time.h"
#include "os/os_port.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int s_tz = 330;                                   // IST default, like UX_TZ_OFFSET_MIN
void os_time_set_tz_minutes(int m) { if (m >= -14 * 60 && m <= 14 * 60) s_tz = m; }
int  os_time_tz_minutes() { return s_tz; }
bool os_time_valid() { return os_utc_now() >= 1704067200; }       // 2024-01-01, same SANE_EPOCH idea as rtc_manager
int64_t os_time_local_seconds() { return os_time_valid() ? os_utc_now() + (int64_t)s_tz * 60 : 0; }

// Howard Hinnant's civil-date algorithms
static int64_t days_from_civil(int y, int m, int d) {
  y -= m <= 2;
  int64_t era = (y >= 0 ? y : y - 399) / 400;
  unsigned yoe = (unsigned)(y - era * 400);
  unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + (int64_t)doe - 719468;
}
static void civil_from_days(int64_t z, int& y, int& m, int& d) {
  z += 719468;
  int64_t era = (z >= 0 ? z : z - 146096) / 146097;
  unsigned doe = (unsigned)(z - era * 146097);
  unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  y = (int)yoe + (int)era * 400;
  unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  unsigned mp = (5 * doy + 2) / 153;
  d = (int)(doy - (153 * mp + 2) / 5 + 1);
  m = (int)(mp < 10 ? mp + 3 : mp - 9);
  y += m <= 2;
}
OsLocal os_local_from_seconds(int64_t ls) {
  OsLocal t{};
  int64_t days = ls >= 0 ? ls / 86400 : -((-ls + 86399) / 86400);
  int64_t sod = ls - days * 86400;
  civil_from_days(days, t.year, t.month, t.day);
  t.hour = (int)(sod / 3600); t.minute = (int)(sod % 3600 / 60); t.second = (int)(sod % 60);
  int64_t w = (days + 4) % 7; if (w < 0) w += 7;       // 1970-01-01 was a Thursday
  t.weekday = (int)w;
  return t;
}
int64_t os_seconds_from_local(int y, int mo, int d, int h, int mi, int s) {
  return days_from_civil(y, mo, d) * 86400 + h * 3600 + mi * 60 + s;
}
static bool num(const char*& p, int digits, int* out) {
  int v = 0;
  for (int i = 0; i < digits; i++) { if (*p < '0' || *p > '9') return false; v = v * 10 + (*p++ - '0'); }
  *out = v; return true;
}
bool os_parse_local_datetime(const char* s, int64_t* out) {
  if (!s) return false;
  int y, mo, d, h, mi, sec = 0;
  const char* p = s;
  if (!num(p, 4, &y) || *p++ != '-' || !num(p, 2, &mo) || *p++ != '-' || !num(p, 2, &d)) return false;
  if (*p != ' ' && *p != 'T') return false;
  p++;
  if (!num(p, 2, &h) || *p++ != ':' || !num(p, 2, &mi)) return false;
  if (*p == ':') { p++; if (!num(p, 2, &sec)) return false; }
  if (*p != 0) return false;
  if (y < 2020 || y > 2099 || mo < 1 || mo > 12 || d < 1 || d > 31 || h > 23 || mi > 59 || sec > 59) return false;
  *out = os_seconds_from_local(y, mo, d, h, mi, sec);
  return true;
}
bool os_parse_hhmm(const char* s, int* minutes) {
  if (!s) return false;
  const char* p = s; int h, m;
  if (!num(p, 2, &h) || *p++ != ':' || !num(p, 2, &m) || *p != 0 || h > 23 || m > 59) return false;
  *minutes = h * 60 + m; return true;
}
void os_format_hhmm(char* out, size_t n, int hour, int minute, bool h12) {
  if (!h12) { snprintf(out, n, "%02d:%02d", hour, minute); return; }
  int h = hour % 12; if (h == 0) h = 12;
  snprintf(out, n, "%d:%02d %s", h, minute, hour < 12 ? "AM" : "PM");
}
