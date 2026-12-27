#include "os/face_data.h"
#include <stdio.h>
#include <string.h>
#include <ctype.h>

const char* face_link_text(OsLinkState s) {
  switch (s) { case OsLinkState::Idle: case OsLinkState::Uploading: return "Connected"; case OsLinkState::Syncing: return "Syncing";
               case OsLinkState::Advertising: return "Waiting"; default: return "Link off"; }
}
void face_fmt_mmss(char* out, size_t cap, uint32_t ms) {
  uint32_t s = (ms + 999) / 1000; snprintf(out, cap, "%u:%02u", (unsigned)(s / 60), (unsigned)(s % 60));
}
const char* face_src_text(FaceSrc s, const FaceData& d, char* out, size_t cap) {
  switch (s) {
    case FaceSrc::TasksTodo:   if (d.synced) snprintf(out, cap, "%d", d.todo); else snprintf(out, cap, "--"); break;
    case FaceSrc::AlarmNext:   snprintf(out, cap, "%s", d.haveAlarm ? d.alarm : "--"); break;
    case FaceSrc::Weather:     if (d.weatherFresh) snprintf(out, cap, "%d\xC2\xB0", d.tempC); else snprintf(out, cap, "--"); break;
    case FaceSrc::WeatherCond: {                       // first word, upper-cased, max 8 chars: "Partly cloudy" -> "PARTLY"
      size_t n = 0; if (d.weatherFresh) while (d.cond[n] && d.cond[n] != ' ' && n < 8 && n + 1 < cap) { out[n] = (char)toupper((unsigned char)d.cond[n]); n++; }
      out[n] = 0; if (!n) snprintf(out, cap, "WEATHER"); break; }
    case FaceSrc::Link:        snprintf(out, cap, "%s", face_link_text(d.link)); break;
    case FaceSrc::Battery:     snprintf(out, cap, "%d%%", d.battery); break;
    case FaceSrc::Focus:       if (d.haveFocus) snprintf(out, cap, "%d%%", d.focus); else snprintf(out, cap, "--"); break;
    case FaceSrc::TasksDone:   snprintf(out, cap, "%d/%d", d.doneN, d.totalN); break;
    case FaceSrc::Timer:       face_fmt_mmss(out, cap, d.timerMs); break;
    case FaceSrc::NotesUnsent: snprintf(out, cap, "%d", d.notesUnsent); break;
    case FaceSrc::NextTask:    if (!d.unlocked) snprintf(out, cap, "Locked"); else if (d.haveNext) snprintf(out, cap, "%s", d.nextTitle);
                               else snprintf(out, cap, "%s", d.synced ? "All clear" : "Not synced");
                               break;
    case FaceSrc::NextTime:    snprintf(out, cap, "%s", d.unlocked && d.haveNext ? d.nextTime : ""); break;
    case FaceSrc::LastNote:    if (!d.haveNote) snprintf(out, cap, "No new activity"); else if (!d.unlocked) snprintf(out, cap, "New activity"); else snprintf(out, cap, "%s", d.lastNote); break;
    case FaceSrc::Seconds:     snprintf(out, cap, "%02d", d.second); break;
    default:                   out[0] = 0; break;
  }
  return out;
}
int face_src_count(FaceSrc s, const FaceData& d) {
  switch (s) { case FaceSrc::TasksTodo: return d.synced ? d.todo : -1; case FaceSrc::NotesUnsent: return d.notesUnsent; default: return -1; }
}
int face_src_pct(FaceSrc s, const FaceData& d) {
  auto clamp = [](int v) { return v < 0 ? 0 : v > 100 ? 100 : v; };
  switch (s) {
    case FaceSrc::Battery: return clamp(d.battery);
    case FaceSrc::Focus:   return d.haveFocus ? clamp(d.focus) : -1;
    case FaceSrc::TasksDone: return d.totalN > 0 ? clamp(d.doneN * 100 / d.totalN) : -1;
    case FaceSrc::Seconds: return d.second * 100 / 60;
    default: return -1;
  }
}
int face_src_dot(FaceSrc s, const FaceData& d) {
  if (s == FaceSrc::Link) return d.link == OsLinkState::Idle || d.link == OsLinkState::Uploading ? 1 : d.link == OsLinkState::Syncing ? 2 : 0;
  if (s == FaceSrc::Battery) return d.battery <= 12 ? 3 : d.battery <= 30 ? 2 : 1;
  return 0;
}
