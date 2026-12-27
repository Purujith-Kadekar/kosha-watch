// Voice notes: record on the watch, the board transcribes and turns the note into a task.
#include "os/shell.h"
#include "os/voice_notes.h"
#include "os/os_events.h"
#include "os/os_time.h"
#include "ux_widgets.h"
#include "os/os_hardware.h"
#include "os/os_media.h"
#include <time.h>
#include <stdio.h>

namespace {
struct VoiceNotesUI { lv_obj_t *page, *rec, *recIcon, *time, *bar, *barFill, *info, *list; bool dirty = true; uint32_t sig = 0; int shownSec = -1, shownW = -1, shownRec = -1; const char* shownInfo = nullptr; };
VoiceNotesUI* ui = nullptr; uint16_t g_del = 0;

const char* status_text(OsNoteStatus s) { switch (s) { case OsNoteStatus::Staged: return "Waiting to send"; case OsNoteStatus::Uploading: return "Sending...";
  case OsNoteStatus::Acked: return "Sent"; case OsNoteStatus::Refused: return "Board refused it"; default: return "Send failed"; } }
void do_del() { if (!voiceNotes.deleteNote(g_del)) ux_toast("Busy - try again shortly", UX_TOAST_ERROR); if (ui) ui->dirty = true; }
void retry_cb(lv_event_t* e) { if (voiceNotes.retryNote((uint16_t)(intptr_t)lv_event_get_user_data(e))) { ux_toast("Will send again", UX_TOAST_OK); if (ui) ui->dirty = true; } }
const char* start_error() {
  switch (voiceNotes.lastError()) {
    case OsVoiceError::NoStorage: return "MP3 partition not available";
    case OsVoiceError::Busy:      return "Converting old notes";
    case OsVoiceError::ListFull:  return "Note list full - delete one";
    case OsVoiceError::NoSpace:   return "Card full - delete notes";
    default:                      return "Microphone not available";
  }
}
void del_cb(lv_event_t* e) { if (lv_event_get_code(e) != LV_EVENT_LONG_PRESSED) return; g_del = (uint16_t)(intptr_t)lv_event_get_user_data(e); ux_confirm("Delete note?", "Removes it from the watch", do_del, "DELETE"); }
void play_cb(lv_event_t* e) {
  uint16_t id = (uint16_t)(intptr_t)lv_event_get_user_data(e);
  if (voiceNotes.playingId() == id) voiceNotes.stopPlayback();
  else if (!voiceNotes.play(id)) ux_toast("Cannot play this note now", UX_TOAST_ERROR);
  if (ui) ui->dirty = true;
}
void convert_cb(lv_event_t*) {
  if (!voiceNotes.converting() && !voiceNotes.startConversion()) ux_toast("MP3 partition not available", UX_TOAST_ERROR);
  if (ui) ui->dirty = true;
}
void rec_tap(void*) {
  if (voiceNotes.state() == OsVoiceState::Recording) { voiceNotes.stopRecording(); os_haptic(OsHaptic::Ok); }
  else if (!voiceNotes.startRecording()) { ux_toast(start_error(), UX_TOAST_ERROR); os_haptic(OsHaptic::Error); return; }
  else os_haptic(OsHaptic::Click);
  if (ui) ui->dirty = true;
}
void rebuild() {
  lv_obj_clean(ui->list);
  int n = voiceNotes.noteCount();
  if (voiceNotes.legacyCount()) {
    char t[40]; snprintf(t, sizeof t, "%d old recording%s", voiceNotes.legacyCount(), voiceNotes.legacyCount() == 1 ? "" : "s");
    lv_obj_t* r = os_row(ui->list, t, voiceNotes.converting() ? "Converting..." : "Tap to convert to MP3", UX_I_REFRESH, ux_pal.accent);
    lv_obj_add_event_cb(r, convert_cb, LV_EVENT_SHORT_CLICKED, nullptr);
  }
  if (!n) { lv_obj_t* l = ux_label(ui->list, "No notes yet.\nTap the button and speak.", UX_F_SMALL, ux_pal.text3); lv_obj_set_width(l, UX_W - 60); lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0); }
  for (int i = 0; i < n; i++) {
    OsVoiceNote v; if (!voiceNotes.noteAt(i, &v)) continue;
    char t[40], s[56]; time_t at = (time_t)v.atLocal; struct tm tmv;
    if (v.atLocal > 946684800 && gmtime_r(&at, &tmv)) strftime(t, sizeof t, "%d %b %H:%M", &tmv); else snprintf(t, sizeof t, "Note %u", (unsigned)v.id);
    snprintf(s, sizeof s, "%d:%02d  -  %s", v.seconds / 60, v.seconds % 60, voiceNotes.playingId() == v.id ? "Playing, tap to stop" : status_text(v.status));
    lv_obj_t* r = os_row(ui->list, t, s, v.status == OsNoteStatus::Acked ? UX_I_CHECK : v.status == OsNoteStatus::Staged || v.status == OsNoteStatus::Uploading ? UX_I_REFRESH : UX_I_WARN,
                         v.status == OsNoteStatus::Acked ? ux_pal.ok : v.status == OsNoteStatus::Refused || v.status == OsNoteStatus::Failed ? ux_pal.danger : ux_pal.text2);
    lv_obj_add_event_cb(r, del_cb, LV_EVENT_LONG_PRESSED, (void*)(intptr_t)v.id);
    lv_obj_add_event_cb(r, play_cb, LV_EVENT_SHORT_CLICKED, (void*)(intptr_t)v.id);
    if (v.status == OsNoteStatus::Failed || v.status == OsNoteStatus::Refused) {
      lv_obj_t* again = os_row(ui->list, "Send again", t, UX_I_REFRESH, ux_pal.accent);
      lv_obj_add_event_cb(again, retry_cb, LV_EVENT_SHORT_CLICKED, (void*)(intptr_t)v.id);
    }
  }
}
void tick(lv_timer_t*) {
  if (!ui) return;
  // Runs every 100 ms: touch LVGL only when something changed, or each call would invalidate and redraw.
  OsVoiceState vs = voiceNotes.state();
  bool recording = vs == OsVoiceState::Recording;
  int sec = recording ? voiceNotes.recordSeconds() : 0;
  if (sec != ui->shownSec) { ui->shownSec = sec; char b[24]; snprintf(b, sizeof b, "%d:%02d", sec / 60, sec % 60); lv_label_set_text(ui->time, b); }
  if ((int)recording != ui->shownRec) { ui->shownRec = recording; lv_obj_set_style_bg_color(ui->rec, recording ? ux_pal.danger : ux_pal.accent, 0); }
  int w = recording ? 8 + (UX_W - 120 - 8) * voiceNotes.level() / 100 : 8;
  if (w != ui->shownW) { ui->shownW = w; lv_obj_set_width(ui->barFill, w); }
  if (voiceNotes.playingId() || voiceNotes.converting()) os_display_keep_awake();
  const char* st = voiceNotes.converting() ? "Converting old notes..." : recording ? "Recording - tap to stop" : vs == OsVoiceState::Uploading ? "Sending to the board..."
                 : voiceNotes.lastError() == OsVoiceError::WriteFailed ? "Card full or removed"
                 : vs == OsVoiceState::Failed ? "Last upload failed" : ventunoLink.connected() ? "Tap to record" : "Tap to record (board offline)";
  if (st != ui->shownInfo) { ui->shownInfo = st; lv_label_set_text(ui->info, st); }
  uint32_t sig = (uint32_t)voiceNotes.noteCount() * 31u + (uint32_t)voiceNotes.state();
  sig += (uint32_t)voiceNotes.playingId() * 7919u + (uint32_t)voiceNotes.legacyCount() * 104729u + (voiceNotes.converting() ? 1u : 0u);
  for (int i = 0; i < voiceNotes.noteCount(); i++) { OsVoiceNote v; voiceNotes.noteAt(i, &v); sig = sig * 131u + (uint32_t)v.status + v.id; }
  if (ui->dirty || sig != ui->sig) { ui->dirty = false; ui->sig = sig; rebuild(); }
}
class NotesApp : public WatchApp {
public:
  const OsAppInfo& info() const override { static const OsAppInfo i = {"notes", "Voice notes", UX_I_NOTE, 3, true}; return i; }
  lv_obj_t* create(AppCtx& c) override {
    ui = new VoiceNotesUI(); ui->page = os_app_page("Voice");
    ui->rec = ux_card(ui->page, 120, 120); lv_obj_set_style_radius(ui->rec, LV_RADIUS_CIRCLE, 0); lv_obj_set_pos(ui->rec, (UX_W - 120) / 2, UX_TITLE_H + 14);
    lv_obj_set_style_bg_color(ui->rec, ux_pal.accent, 0);
    ui->recIcon = ux_icon(ui->rec, UX_I_NOTE, UX_ICON_L, ux_pal.on_accent); lv_obj_center(ui->recIcon); ux_tappable(ui->rec, rec_tap, nullptr);
    ui->time = ux_label(ui->page, "0:00", UX_F_HEAD, ux_pal.text); lv_obj_set_width(ui->time, UX_W); lv_obj_set_style_text_align(ui->time, LV_TEXT_ALIGN_CENTER, 0); lv_obj_set_pos(ui->time, 0, UX_TITLE_H + 146);
    ui->bar = ux_plain(ui->page, 60, UX_TITLE_H + 194, UX_W - 120, 8); lv_obj_set_style_bg_color(ui->bar, ux_pal.surface, 0); lv_obj_set_style_bg_opa(ui->bar, LV_OPA_COVER, 0); lv_obj_set_style_radius(ui->bar, 4, 0);
    ui->barFill = ux_plain(ui->bar, 0, 0, 8, 8); lv_obj_set_style_bg_color(ui->barFill, ux_pal.ok, 0); lv_obj_set_style_bg_opa(ui->barFill, LV_OPA_COVER, 0); lv_obj_set_style_radius(ui->barFill, 4, 0);
    ui->info = ux_label(ui->page, "", UX_F_CAPTION, ux_pal.text3); lv_obj_set_width(ui->info, UX_W); lv_obj_set_style_text_align(ui->info, LV_TEXT_ALIGN_CENTER, 0); lv_obj_set_pos(ui->info, 0, UX_TITLE_H + 210);
    ui->list = ux_plain(ui->page, 0, UX_TITLE_H + 244, UX_W, UX_H - UX_TITLE_H - 244);
    lv_obj_set_flex_flow(ui->list, LV_FLEX_FLOW_COLUMN); lv_obj_set_flex_align(ui->list, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(ui->list, 8, 0); lv_obj_set_style_pad_bottom(ui->list, 30, 0); ux_make_scroll_y(ui->list);
    c.timer(tick, 100, nullptr);
    return ui->page;
  }
  void destroy() override { voiceNotes.stopPlayback(); if (voiceNotes.state() == OsVoiceState::Recording) voiceNotes.stopRecording(); delete ui; ui = nullptr; }   // leaving never loses a recording
};
NotesApp inst;
}
WatchApp* os_app_notes() { return &inst; }
