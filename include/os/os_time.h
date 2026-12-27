#pragma once
// ═══════════════════════════════════════════════════════════════════════════════
//  os_time.h — ONE clock for the whole OS (UTC from the RTC + the user's time-zone offset).
//  Alarm times from the board are LOCAL wall-clock; "local seconds" below means the wall-clock
//  reading expressed as seconds since 1970 (as if the local time were UTC). Comparing local seconds
//  with local seconds is DST-proof for a fixed-offset display zone (IST has no DST).
// ═══════════════════════════════════════════════════════════════════════════════
#include <stdint.h>
#include <stddef.h>

struct OsLocal { int year, month, day, hour, minute, second, weekday; };   // weekday 0 = Sunday

void     os_time_set_tz_minutes(int m);
int      os_time_tz_minutes();
bool     os_time_valid();                                    // RTC set and sane
int64_t  os_time_local_seconds();                            // 0 when invalid
OsLocal  os_local_from_seconds(int64_t localSeconds);
int64_t  os_seconds_from_local(int y, int mo, int d, int h, int mi, int s);
// Parse "YYYY-MM-DD HH:MM" or "YYYY-MM-DDTHH:MM[:SS]" (local wall clock) -> local seconds; false if malformed.
bool     os_parse_local_datetime(const char* s, int64_t* out);
// Parse "HH:MM" -> minutes of day, false if malformed.
bool     os_parse_hhmm(const char* s, int* minutes);
void     os_format_hhmm(char* out, size_t n, int hour, int minute, bool h12);
