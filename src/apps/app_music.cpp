// Music: browse the MP3 partition (paged), play, and the now-playing row in the control centre.
// Playback belongs to services/music_player.*: leaving or locking the app does not stop it.
#include "os/os_psram.h"
#include "os/shell.h"
#include "os/os_apphost.h"
#include "os/os_hardware.h"
#include "os/music_player.h"
#include "ux_widgets.h"
#include "ux_screens.h"
#include "ux_music_icons.h"
#include <string.h>
#include <stdio.h>

namespace {
void fmt_time(char* out, size_t cap, uint32_t ms) { snprintf(out, cap, "%u:%02u", (unsigned)(ms / 60000), (unsigned)(ms / 1000 % 60)); }
void set_text(lv_obj_t* l, const char* t) { if (strcmp(lv_label_get_text(l), t)) lv_label_set_text(l, t); }   // no redraw if unchanged

lv_obj_t* round_button(lv_obj_t* parent, int size, const char* glyph, const lv_font_t* f, UxTapFn fn, lv_obj_t** icon = nullptr) {
  lv_obj_t* b = ux_card(parent, size, size);
  lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, 0);
  lv_obj_set_style_pad_all(b, 0, 0);
  lv_obj_t* ic = ux_icon(b, glyph, f, ux_pal.text);
  lv_obj_center(ic);
  ux_tappable(b, fn, nullptr);
  if (icon) *icon = ic;
  return b;
}
void do_prev(void*) { musicPlayer.prev(); os_haptic(OsHaptic::Tick); }
void do_toggle(void*) { musicPlayer.toggle(); os_haptic(OsHaptic::Click); }
void do_next(void*) { musicPlayer.next(); os_haptic(OsHaptic::Tick); }

void do_close(void*) { musicPlayer.stop(); os_haptic(OsHaptic::Click); }   // amp and codec off; the row then hides

// ── control centre row ──────────────────────────────────────────────────────
lv_obj_t *ccTitle = nullptr, *ccSub = nullptr, *ccPlay = nullptr;
void cc_build(lv_obj_t* box) {
  ccTitle = ux_label(box, "", UX_F_SMALL, ux_pal.text); lv_obj_set_pos(ccTitle, 28, 12);
  lv_obj_set_size(ccTitle, 114, lv_font_get_line_height(UX_F_SMALL)); lv_label_set_long_mode(ccTitle, LV_LABEL_LONG_DOT);
  ccSub = ux_label(box, "", UX_F_CAPTION, ux_pal.text3); lv_obj_set_pos(ccSub, 28, 44);
  lv_obj_set_size(ccSub, 114, lv_font_get_line_height(UX_F_CAPTION)); lv_label_set_long_mode(ccSub, LV_LABEL_LONG_DOT);
  lv_obj_set_pos(round_button(box, 50, UX_I_PREV, UX_ICON_S, do_prev), 150, 15);
  lv_obj_set_pos(round_button(box, 58, UX_I_PLAY, UX_ICON_M, do_toggle, &ccPlay), 206, 11);
  lv_obj_set_pos(round_button(box, 50, UX_I_NEXT, UX_ICON_S, do_next), 270, 15);
  lv_obj_set_pos(round_button(box, 50, UX_I_XMARK, UX_ICON_S, do_close), 336, 15);
}
bool cc_refresh() {
  MusicStatus s = musicPlayer.status();
  if (!s.hasTrack) return false;
  set_text(ccTitle, s.title);
  set_text(ccSub, s.holds ? "On hold" : s.state == MusicState::Playing ? (s.artist[0] ? s.artist : "Playing") : "Paused");
  set_text(ccPlay, s.state == MusicState::Playing ? UX_I_PAUSE : UX_I_PLAY);
  return true;
}

// ── the app ─────────────────────────────────────────────────────────────────
struct MusicUI {
  lv_obj_t *page, *browser, *list, *mini, *miniTitle, *miniPlay, *player;
  lv_obj_t *title, *artist, *seek, *tPos, *tDur, *playIcon, *shufIcon, *repIcon, *repLbl, *vol, *volIcon, *note;
  int offset = 0;                      // first entry of the page shown
  uint32_t gen = 0, serial = 0;
  bool card = false, busy = false, hadTrack = false, showPlayer = false, dirty = true;
  int shownSec = -1, shownPm = -1;
  MusicError err = MusicError::None;
};
MusicUI* ui = nullptr;
int g_openDir = 0;                     // page offset to restore when coming back to the app
OS_PSRAM_BSS char g_lastDir[MUSIC_PATH_MAX];

void show_player(bool on) {
  if (!ui) return;
  ui->showPlayer = on;
  if (on) { lv_obj_remove_flag(ui->player, LV_OBJ_FLAG_HIDDEN); lv_obj_add_flag(ui->browser, LV_OBJ_FLAG_HIDDEN); }
  else { lv_obj_add_flag(ui->player, LV_OBJ_FLAG_HIDDEN); lv_obj_remove_flag(ui->browser, LV_OBJ_FLAG_HIDDEN); }
}
void open_dir(const char* dir) { g_openDir = 0; musicPlayer.browse(dir); }
void go_up(void*) {
  char d[MUSIC_PATH_MAX]; musicPlayer.listDir(d, sizeof d);
  char* s = strrchr(d, '/'); if (s) *s = 0; else d[0] = 0;
  open_dir(d);
}
void tap_entry(void* p) {
  int i = (int)(intptr_t)p;
  MusicEntry e;
  if (!ui || ui->gen != musicPlayer.listGen() || !musicPlayer.entryAt(i, e)) return;
  if (e.isDir) {
    char d[MUSIC_PATH_MAX]; musicPlayer.listDir(d, sizeof d);
    size_t n = strlen(d);
    if (n + strlen(e.name) + 2 > sizeof d) { ux_toast("Folder path too long", UX_TOAST_ERROR); return; }
    snprintf(d + n, sizeof d - n, "%s%s", n ? "/" : "", e.name);
    open_dir(d);
  } else {
    musicPlayer.playEntry(i, ui->gen);
    show_player(true);
  }
  os_haptic(OsHaptic::Tick);
}
void page_move(void* p) {
  if (!ui) return;
  ui->offset += (int)(intptr_t)p;
  if (ui->offset < 0) ui->offset = 0;
  ui->dirty = true;
}
void message(const char* glyph, const char* head, const char* body) {
  lv_obj_t* ic = ux_icon(ui->list, glyph, UX_ICON_L, ux_pal.text3); (void)ic;
  ux_label(ui->list, head, UX_F_HEAD, ux_pal.text);
  lv_obj_t* l = ux_label(ui->list, body, UX_F_SMALL, ux_pal.text3);
  lv_obj_set_width(l, UX_W - 60); lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
}
lv_obj_t* row(const char* title, const char* glyph, lv_color_t col, UxTapFn fn, int arg) {
  lv_obj_t* r = os_row(ui->list, title, "", glyph, col);
  ux_tappable(r, fn, (void*)(intptr_t)arg);
  return r;
}
void rebuild_list() {
  lv_obj_clean(ui->list);
  lv_obj_scroll_to_y(ui->list, 0, LV_ANIM_OFF);
  if (!ui->card) { message(UX_I_SDCARD, "No card", "Insert the SD card with your MP3 partition."); return; }
  if (ui->busy) { message(UX_I_MUSIC, "Reading...", ""); return; }
  char dir[MUSIC_PATH_MAX]; musicPlayer.listDir(dir, sizeof dir);
  int n = musicPlayer.entryCount();
  if (dir[0]) { const char* s = strrchr(dir, '/'); row(s ? s + 1 : dir, UX_I_CHEV_L, ux_pal.text2, go_up, 0); }
  if (!n) {
    if (dir[0]) message(UX_I_MUSIC, "No music", "No MP3 files in this folder.");
    else message(UX_I_MUSIC, "No music", "Copy .mp3 files or folders to the MP3 partition.");
    return;
  }
  if (ui->offset >= n) ui->offset = (n - 1) / MUSIC_PAGE_SIZE * MUSIC_PAGE_SIZE;
  if (ui->offset > 0) row("Previous page", UX_I_CHEV_L, ux_pal.accent, page_move, -MUSIC_PAGE_SIZE);
  int end = ui->offset + MUSIC_PAGE_SIZE; if (end > n) end = n;
  for (int i = ui->offset; i < end; i++) {
    MusicEntry e; if (!musicPlayer.entryAt(i, e)) continue;
    char name[MUSIC_NAME_MAX];
    if (e.isDir) snprintf(name, sizeof name, "%s", e.name); else mp3_title_from_name(e.name, name, sizeof name);
    row(name, e.isDir ? UX_I_FOLDER : UX_I_MUSIC, e.isDir ? ux_pal.accent : ux_pal.text2, tap_entry, i);
  }
  if (end < n) {
    char t[48]; snprintf(t, sizeof t, "More (%d left)", n - end);
    row(t, UX_I_CHEV_R, ux_pal.accent, page_move, MUSIC_PAGE_SIZE);
  } else if (musicPlayer.listTruncated()) ux_label(ui->list, "Too many files: list cut off", UX_F_CAPTION, ux_pal.warn);
}

void seek_released(lv_event_t* e) { musicPlayer.seekPermille(lv_slider_get_value((lv_obj_t*)lv_event_get_target(e))); }
void vol_changed(lv_event_t* e) { musicPlayer.setVolume(lv_slider_get_value((lv_obj_t*)lv_event_get_target(e))); }
void vol_released(lv_event_t*) { musicPlayer.savePrefs(); }
void do_shuffle(void*) { musicPlayer.setShuffle(!musicPlayer.status().shuffle); musicPlayer.savePrefs(); os_haptic(OsHaptic::Tick); }
void do_repeat(void*) {
  MusicRepeat r = musicPlayer.status().repeat;
  musicPlayer.setRepeat(r == MusicRepeat::Off ? MusicRepeat::All : r == MusicRepeat::All ? MusicRepeat::One : MusicRepeat::Off);
  musicPlayer.savePrefs(); os_haptic(OsHaptic::Tick);
}
void do_files(void*) { show_player(false); os_haptic(OsHaptic::Tick); }
void do_open_player(void*) { show_player(true); os_haptic(OsHaptic::Tick); }

lv_obj_t* slider(lv_obj_t* parent, int x, int y, int w, int lo, int hi) {
  lv_obj_t* s = lv_slider_create(parent);
  lv_obj_set_size(s, w, 10); lv_obj_set_pos(s, x, y);
  lv_obj_set_style_pad_all(s, 8, LV_PART_KNOB);
  lv_obj_set_ext_click_area(s, 16);
  lv_slider_set_range(s, lo, hi);
  return s;
}
lv_obj_t* area(lv_obj_t* page) { return ux_plain(page, 0, UX_TITLE_H, UX_W, UX_H - UX_TITLE_H); }

void build(lv_obj_t* page) {
  ui->browser = area(page);
  ui->list = ux_plain(ui->browser, 0, 0, UX_W, UX_H - UX_TITLE_H);
  lv_obj_set_flex_flow(ui->list, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_flex_align(ui->list, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_row(ui->list, 8, 0); lv_obj_set_style_pad_bottom(ui->list, 30, 0);
  ux_make_scroll_y(ui->list);
  // mini player: title (tap to open) and play/pause
  ui->mini = ux_card(ui->browser, UX_W - 24, 68);
  lv_obj_set_pos(ui->mini, 12, UX_H - UX_TITLE_H - 98);
  lv_obj_set_style_pad_all(ui->mini, 0, 0);
  ui->miniTitle = ux_label(ui->mini, "", UX_F_SMALL, ux_pal.text); lv_obj_set_pos(ui->miniTitle, 18, 20);
  lv_obj_set_size(ui->miniTitle, UX_W - 130, lv_font_get_line_height(UX_F_SMALL)); lv_label_set_long_mode(ui->miniTitle, LV_LABEL_LONG_DOT);
  ux_tappable(ui->mini, do_open_player, nullptr);
  lv_obj_set_pos(round_button(ui->mini, 56, UX_I_PLAY, UX_ICON_S, do_toggle, &ui->miniPlay), UX_W - 24 - 64, 6);
  lv_obj_add_flag(ui->mini, LV_OBJ_FLAG_HIDDEN);

  // now playing
  ui->player = area(page);
  ui->title = ux_marquee(ui->player, UX_W - 40, UX_F_HEAD, ux_pal.text, true, lv_color_black()); lv_obj_set_pos(ui->title, 20, 6);
  ui->artist = ux_label(ui->player, "", UX_F_SMALL, ux_pal.text2); lv_obj_set_pos(ui->artist, 20, 52);
  lv_obj_set_size(ui->artist, UX_W - 40, lv_font_get_line_height(UX_F_SMALL)); lv_label_set_long_mode(ui->artist, LV_LABEL_LONG_DOT);
  lv_obj_set_style_text_align(ui->artist, LV_TEXT_ALIGN_CENTER, 0);
  ui->seek = slider(ui->player, 36, 108, UX_W - 72, 0, 1000);
  lv_obj_add_event_cb(ui->seek, seek_released, LV_EVENT_RELEASED, nullptr);
  ui->tPos = ux_label(ui->player, "0:00", UX_F_CAPTION, ux_pal.text3); lv_obj_set_pos(ui->tPos, 28, 130);
  ui->tDur = ux_label(ui->player, "0:00", UX_F_CAPTION, ux_pal.text3); lv_obj_align(ui->tDur, LV_ALIGN_TOP_RIGHT, -28, 130);
  lv_obj_set_pos(round_button(ui->player, 84, UX_I_PREV, UX_ICON_M, do_prev), 45, 172);
  lv_obj_set_pos(round_button(ui->player, 108, UX_I_PLAY, UX_ICON_L, do_toggle, &ui->playIcon), 151, 160);
  lv_obj_set_pos(round_button(ui->player, 84, UX_I_NEXT, UX_ICON_M, do_next), 281, 172);
  lv_obj_set_pos(round_button(ui->player, 64, UX_I_SHUFFLE, UX_ICON_S, do_shuffle, &ui->shufIcon), 92, 282);
  lv_obj_t* rep = round_button(ui->player, 64, UX_I_REPEAT, UX_ICON_S, do_repeat, &ui->repIcon);
  lv_obj_set_pos(rep, 254, 282);
  ui->repLbl = ux_label(rep, "", UX_F_CAPTION, ux_pal.accent); lv_obj_align(ui->repLbl, LV_ALIGN_BOTTOM_MID, 0, 2);
  ui->note = ux_label(ui->player, "", UX_F_CAPTION, ux_pal.warn); lv_obj_set_width(ui->note, UX_W); lv_obj_set_pos(ui->note, 0, 352);
  lv_obj_set_style_text_align(ui->note, LV_TEXT_ALIGN_CENTER, 0);
  ui->volIcon = ux_icon(ui->player, UX_I_VOL_HIGH, UX_ICON_S, ux_pal.text2); lv_obj_set_pos(ui->volIcon, 30, 380);
  ui->vol = slider(ui->player, 78, 386, UX_W - 180, 0, 100);
  lv_obj_add_event_cb(ui->vol, vol_changed, LV_EVENT_VALUE_CHANGED, nullptr);
  lv_obj_add_event_cb(ui->vol, vol_released, LV_EVENT_RELEASED, nullptr);
  lv_slider_set_value(ui->vol, musicPlayer.status().volume, LV_ANIM_OFF);
  lv_obj_t* files = ux_card(ui->player, 72, 52); lv_obj_set_pos(files, UX_W - 84, 366); lv_obj_set_style_pad_all(files, 0, 0);
  lv_obj_t* fi = ux_icon(files, UX_I_LIST, UX_ICON_S, ux_pal.text); lv_obj_center(fi);
  ux_tappable(files, do_files, nullptr);
  lv_obj_add_flag(ui->player, LV_OBJ_FLAG_HIDDEN);
}

// Every 200 ms. Touches LVGL only when something changed.
void tick(lv_timer_t*) {
  if (!ui) return;
  bool card = musicPlayer.cardPresent();
  if (card != ui->card) { ui->card = card; ui->dirty = true; if (card) musicPlayer.browse(g_lastDir); else g_lastDir[0] = 0; }
  bool busy = musicPlayer.listBusy();
  if (busy != ui->busy) { ui->busy = busy; ui->dirty = true; }
  uint32_t gen = musicPlayer.listGen();
  if (gen != ui->gen) {
    ui->gen = gen; ui->offset = g_openDir; g_openDir = 0; ui->dirty = true;
    musicPlayer.listDir(g_lastDir, sizeof g_lastDir);
  }
  if (ui->dirty) { ui->dirty = false; rebuild_list(); }

  MusicStatus s = musicPlayer.status();
  if (s.hasTrack != ui->hadTrack) {
    ui->hadTrack = s.hasTrack;
    lv_obj_set_height(ui->list, UX_H - UX_TITLE_H - (s.hasTrack ? 104 : 0));
    if (s.hasTrack) lv_obj_remove_flag(ui->mini, LV_OBJ_FLAG_HIDDEN);
    else { lv_obj_add_flag(ui->mini, LV_OBJ_FLAG_HIDDEN); ui->serial = 0; if (ui->showPlayer) show_player(false); }
  }
  if (s.error != ui->err) {
    ui->err = s.error;
    if (s.error == MusicError::BadFile) ux_toast("Cannot play this file", UX_TOAST_ERROR);
    else if (s.error == MusicError::NoAudio) ux_toast("Audio not available", UX_TOAST_ERROR);
    else if (s.error == MusicError::NoCard) ux_toast("Card removed - music stopped", UX_TOAST_ERROR);
  }
  const char* glyph = s.state == MusicState::Playing ? UX_I_PAUSE : UX_I_PLAY;
  if (s.hasTrack) { set_text(ui->miniTitle, s.title); set_text(ui->miniPlay, glyph); }
  if (!ui->showPlayer || !s.hasTrack) return;
  if (s.serial != ui->serial) { ui->serial = s.serial; ux_marquee_set(ui->title, s.title); set_text(ui->artist, s.artist); ui->shownSec = ui->shownPm = -1; }
  set_text(ui->playIcon, glyph);
  set_text(ui->note, s.holds & MUSIC_HOLD_MIC ? "Paused while the microphone is in use" : s.holds & MUSIC_HOLD_ALERT ? "Paused for an alert" : "");
  int sec = (int)(s.posMs / 1000);
  if (sec != ui->shownSec) {
    ui->shownSec = sec;
    char a[16], b[16]; fmt_time(a, sizeof a, s.posMs); fmt_time(b, sizeof b, s.durMs);
    set_text(ui->tPos, a); set_text(ui->tDur, b);
    lv_obj_align(ui->tDur, LV_ALIGN_TOP_RIGHT, -28, 130);
  }
  int pm = s.durMs ? (int)((uint64_t)s.posMs * 1000 / s.durMs) : 0;
  if (pm != ui->shownPm && !lv_obj_has_state(ui->seek, LV_STATE_PRESSED)) { ui->shownPm = pm; lv_slider_set_value(ui->seek, pm, LV_ANIM_OFF); }
  lv_color_t on = ux_pal.accent, off = ux_pal.text3;
  lv_color_t sc = s.shuffle ? on : off, rc = s.repeat != MusicRepeat::Off ? on : off;
  if (!lv_color_eq(lv_obj_get_style_text_color(ui->shufIcon, LV_PART_MAIN), sc)) lv_obj_set_style_text_color(ui->shufIcon, sc, 0);
  if (!lv_color_eq(lv_obj_get_style_text_color(ui->repIcon, LV_PART_MAIN), rc)) lv_obj_set_style_text_color(ui->repIcon, rc, 0);
  set_text(ui->repLbl, s.repeat == MusicRepeat::One ? "1" : "");
  set_text(ui->volIcon, s.volume == 0 ? UX_I_VOL_OFF : s.volume < 50 ? UX_I_VOL_LOW : UX_I_VOL_HIGH);
}

class MusicApp : public WatchApp {
public:
  const OsAppInfo& info() const override { static const OsAppInfo i = {"music", "Music", UX_I_MUSIC, 4, true}; return i; }
  lv_obj_t* create(AppCtx& c) override {
    ui = new MusicUI();
    ui->page = os_app_page("Music");
    build(ui->page);
    ui->card = musicPlayer.cardPresent();
    g_openDir = 0;
    if (ui->card) { musicPlayer.browse(g_lastDir); ui->busy = musicPlayer.listBusy(); }
    ui->gen = musicPlayer.listGen();
    rebuild_list(); ui->dirty = false;
    if (musicPlayer.status().state == MusicState::Playing) show_player(true);
    c.timer(tick, 200, nullptr);
    tick(nullptr);
    return ui->page;
  }
  void destroy() override { musicPlayer.savePrefs(); delete ui; ui = nullptr; }     // playback carries on
  bool onBack() override {
    if (!ui) return false;
    if (ui->showPlayer) { show_player(false); return true; }
    char d[MUSIC_PATH_MAX]; musicPlayer.listDir(d, sizeof d);
    if (d[0] && ui->card) { go_up(nullptr); return true; }
    return false;
  }
};
MusicApp inst;
}

WatchApp* os_app_music() {
#if OS_DEVICE
  os_music_device_init();
#endif
  ux_panel_set_row(86, cc_build, cc_refresh);
  return &inst;
}
