// Music player tests: paged library, ID3, real Helix decode into a fake speaker, holds, card removal, the app and the
// control-centre row.   make -f Makefile.music LVGL_DIR=/path/to/lvgl-9.2.2 -j4 && mkdir -p shots && ./test_music
// Needs ffmpeg to make the MP3 fixtures (skips with a message without it).
#include "lvgl.h"
#include "ux_theme.h"
#include "ux_backend.h"
#include "ux_screens.h"
#include "ux_nav.h"
#include "ux_widgets.h"
#include "ux_music_icons.h"
#include "ap_mode_manager.h"
#include "os/shell.h"
#include "os/os_security.h"
#include "os/os_storage.h"
#include "os/os_events.h"
#include "os/os_time.h"
#include "os/os_timers.h"
#include "os/os_apphost.h"
#include "os/os_port.h"
#include "os/music_player.h"
#include "board_sim.h"
#include "haptic_manager.h"
#include <vector>
#include <string>
#include <string.h>
#include <stdio.h>
#include <functional>
#include <stdlib.h>
#include <math.h>
#include <sys/stat.h>
#include <unistd.h>
extern int os_pinpad_slot_of(int digit);
MusicDecoder* os_music_helix_decoder();

#include "harness_core.inc"
#include "mock_backend.inc"

static int g_ok = 0, g_bad = 0;
#define EXPECT(c, msg) do { if (c) g_ok++; else { g_bad++; printf("  FAIL  %s   (%s) line %d\n", msg, #c, __LINE__); } } while (0)
static FakeRadio g_radio;
static int64_t g_utcBase = 0; static uint32_t g_utcT0 = 0;
static int64_t utc_src() { return g_utcBase + (int64_t)(g_os_ms - g_utcT0) / 1000; }

// ── the card ─────────────────────────────────────────────────────────────────
static bool g_card = false;
// the media flag is the real one (os/os_media.cpp); it follows g_card below
#define ROOT "/tmp/osfs_mu/mp3"

// ── fake speaker: drains in virtual real time, remembers what was "heard" ────
struct FakeSink : MusicSink {
  static const int CAP = 32768;
  bool micBusy = false, running = false, dead = false;
  int rate = 44100, count = 0, volume = -1, starts = 0, lastStartRate = 0, underruns = 0;
  uint32_t last = 0;
  std::vector<int16_t> l, r;
  void drain() {
    uint32_t now = g_os_ms;
    if (running) { long n = (long)(now - last) * rate / 1000; if (n >= count) { if (count == 0 && n > 0) underruns++; count = 0; } else count -= (int)n; }
    last = now;
  }
  bool start(int rt) override { if (micBusy || dead) return false; drain(); rate = lastStartRate = rt; running = true; starts++; last = g_os_ms; return true; }
  int write(const int16_t* s, int n) override {
    if (micBusy || !running) return -1;
    drain();
    if (n > CAP - count) n = CAP - count;
    for (int i = 0; i < n; i++) { l.push_back(s[2 * i]); r.push_back(s[2 * i + 1]); }
    count += n; return n;
  }
  void pause() override { drain(); running = false; }
  void flush() override { drain(); l.resize(l.size() - count); r.resize(r.size() - count); count = 0; }
  uint32_t bufferedMs() override { drain(); return (uint32_t)((uint64_t)count * 1000 / rate); }
  bool blocked() override { return micBusy; }
  void setVolume(int v) override { volume = v; }
  void clear() { l.clear(); r.clear(); count = 0; underruns = 0; }
};
static FakeSink sink;
static MusicPlayer& P = musicPlayer;

// Virtual time with the player task running alongside the UI.
static void run(int ms) {
  for (int t = 0; t < ms; t += 4) { step(4); for (int k = 0; k < 200 && P.pump() == 0; k++) {} }
}
static MusicStatus S() { return P.status(); }
// dominant frequency of what was heard, from rising zero crossings
static double freq(const std::vector<int16_t>& v, int rate, size_t from, size_t n) {
  if (from + n > v.size()) return 0;
  int c = 0; size_t first = 0, last = 0;
  for (size_t i = from + 1; i < from + n; i++) if (v[i - 1] < 0 && v[i] >= 0) { if (!c) first = i; last = i; c++; }
  return c > 1 ? (double)(c - 1) * rate / (last - first) : 0;
}
static lv_obj_t* find_in(lv_obj_t* root, const char* text) {
  for (uint32_t i = 0; i < lv_obj_get_child_count(root); i++) {
    lv_obj_t* c = lv_obj_get_child(root, i);
    if (lv_obj_has_flag(c, LV_OBJ_FLAG_HIDDEN)) continue;
    if (lv_obj_check_type(c, &lv_label_class) && strstr(lv_label_get_text(c), text)) return c;
    if (lv_obj_t* f = find_in(c, text)) return f;
  }
  return nullptr;
}
static bool on_screen(const char* text) { lv_obj_t* t = ux_nav_top(); return t && find_in(t, text); }
static bool on_top(const char* text) { return find_in(lv_layer_top(), text) != nullptr; }
static void pad_enter(const char* pin) {
  for (const char* c = pin; *c; c++) {
    int slot = os_pinpad_slot_of(*c - '0'); if (slot < 0) return;
    int col = slot <= 8 ? slot % 3 : 1, row = slot <= 8 ? slot / 3 : 3;
    tap(37 + col * 116 + 52, 226 + row * 68 + 28); step(60);
  }
  step(600);
}
static void pull_down() { drag(205, 8, 205, 300, 260); up(); run(700); }
// taps what is actually visible (tap_label also matches hidden widgets)
static bool press_in(lv_obj_t* root, const char* text) {
  lv_obj_t* l = root ? find_in(root, text) : nullptr;
  if (!l) return false;
  lv_obj_t* t = lv_obj_get_parent(l);
  lv_obj_scroll_to_view_recursive(t, LV_ANIM_OFF); lv_refr_now(NULL);
  lv_area_t a; lv_obj_get_coords(t, &a); tap((a.x1 + a.x2) / 2, (a.y1 + a.y2) / 2); run(400);
  return true;
}
static bool press(const char* text) { run(400); return press_in(ux_nav_top(), text); }

static void sh(const std::string& c) { if (system(c.c_str())) { printf("command failed: %s\n", c.c_str()); exit(2); } }
static void tone(const char* file, int hz, double secs, int rate, int ch, const char* extra = "-b:a 128k") {
  char c[1024];
  snprintf(c, sizeof c, "ffmpeg -nostdin -loglevel error -y -f lavfi -i 'sine=frequency=%d:sample_rate=%d:duration=%g' -ac %d -ar %d %s '%s'", hz, rate, secs, ch, rate, extra, file);
  sh(c);
}
static void make_card() {
  sh("rm -rf /tmp/osfs_mu && mkdir -p /tmp/osfs_mu/lfs /tmp/osfs_mu/sd shots && mkdir -p " ROOT "/Albums/Deep " ROOT "/Many " ROOT "/Empty " ROOT "/Broken " ROOT "/.hidden");
  tone(ROOT "/a_cd.mp3", 440, 8, 44100, 2, "-b:a 128k -id3v2_version 3 -metadata title='Blue Hour' -metadata artist='The Testers'");
  tone(ROOT "/b_dvd.mp3", 1000, 6, 48000, 2, "-q:a 4 -id3v2_version 4 -metadata title='Caf\xc3\xa9 Noir' -metadata artist='Zo\xc3\xab'");   // VBR with a Xing header
  tone(ROOT "/c_voice.mp3", 300, 5, 16000, 1, "-b:a 32k -id3v2_version 0 -write_xing 0");                                     // no tag at all
  tone(ROOT "/d_old.mp3", 600, 3, 44100, 2, "-b:a 96k -id3v2_version 0 ");
  tone(ROOT "/e_utf16.mp3", 500, 3, 44100, 2, "-b:a 96k -id3v2_version 3 -metadata title='\xc3\x9c" "ber \xc3\xb1' -metadata artist=''");
  { FILE* f = fopen(ROOT "/d_old.mp3", "ab"); char tag[128] = "TAG"; strcpy(tag + 3, "Old Tag"); strcpy(tag + 33, "V1"); tag[127] = (char)255; fwrite(tag, 1, 128, f); fclose(f); }
  sh("cp " ROOT "/a_cd.mp3 " ROOT "/Albums/Deep/deep.mp3");
  sh("echo hello > " ROOT "/notes.txt && touch " ROOT "/._resource.mp3 && cp " ROOT "/d_old.mp3 " ROOT "/.hidden/x.mp3");
  tone("/tmp/osfs_mu/tiny.mp3", 700, 1, 44100, 2);
  for (int i = 0; i < 450; i++) { char c[256]; snprintf(c, sizeof c, "cp /tmp/osfs_mu/tiny.mp3 '" ROOT "/Many/Track %03d.mp3'", i); sh(c); }
  sh("head -c 20000 /dev/zero > " ROOT "/Broken/1_zeros.mp3 && : > " ROOT "/Broken/2_empty.mp3");
  sh("head -c 9000 " ROOT "/a_cd.mp3 > " ROOT "/Broken/3_truncated.mp3");
  sh("cp /tmp/osfs_mu/tiny.mp3 " ROOT "/Broken/4_good.mp3");
}
static int index_of(const char* name) {
  MusicEntry e; for (int i = 0; i < P.entryCount(); i++) if (P.entryAt(i, e) && !strcmp(e.name, name)) return i;
  return -1;
}
static void browse(const char* d) { P.browse(d); run(40); }
static void play(const char* name) { sink.clear(); P.playEntry(index_of(name), P.listGen()); run(40); }

int main() {
  setvbuf(stdout, nullptr, _IONBF, 0);
  if (system("ffmpeg -version >/dev/null 2>&1")) { printf("SKIPPED: ffmpeg not installed\n"); return 0; }
  make_card();
  os_fs_set_root("/tmp/osfs_mu/lfs"); os_fs_set_sd_root("/tmp/osfs_mu/sd");
  g_utcBase = 1796783990 - 4 * 3600; g_utcT0 = 1000;
  os_set_utc_source(utc_src);
  lv_init(); lv_tick_set_cb(tick_cb);
  g_disp = lv_display_create(UX_W, UX_H);
  static uint8_t buf1[UX_W * 40 * 2], buf2[UX_W * 40 * 2];
  lv_display_set_buffers(g_disp, buf1, buf2, sizeof(buf1), LV_DISPLAY_RENDER_MODE_PARTIAL);
  lv_display_set_color_format(g_disp, LV_COLOR_FORMAT_RGB565); lv_display_set_flush_cb(g_disp, flush_cb);
  lv_indev_t* in = lv_indev_create(); lv_indev_set_type(in, LV_INDEV_TYPE_POINTER); lv_indev_set_read_cb(in, indev_read);
  static Mock mock; ux_set_backend(&mock); ux_theme_init(0); haptics.begin();
  OsBootCfg cfg{}; cfg.linkTransport = &g_radio; cfg.fwVersion = "host";
  cfg.hooks.faceVisible = [] { return true; }; cfg.hooks.wakeScreen = [] {}; cfg.hooks.keepAwake = [] {};
  cfg.hooks.writeUtc = [](int64_t u) { g_utcBase = u; g_utcT0 = g_os_ms; };
  os_boot(cfg);
  ux_panel_set_gate(nullptr);
  step(400);
  EXPECT(osSecurity.setInitialPin("482915") == OsPinStatus::Ok, "PIN stored");
  P.begin(&sink, os_music_helix_decoder(), ROOT);
  auto unlock = [] { os_begin_unlock(); step(500); pad_enter("482915"); step(600); os_home(); step(600); };
  auto launch = [] { OsAppHost::launch(OsAppHost::find("music")); run(600); };

  printf("== no card\n");
  unlock(); EXPECT(OsAppHost::find("music") >= 0, "Music is registered"); launch();
  EXPECT(on_screen("No card"), "no-card state"); shot("mu01_no_card");

  printf("== library\n");
  os_media_set_mounted(g_card = true); run(600);
  EXPECT(!on_screen("No card") && on_screen("Albums") && on_screen("a_cd") && !on_screen("notes"), "card inserted: listing appears");
  EXPECT(P.entryCount() == 9, "4 folders + 5 MP3s; hidden files and other types left out");
  { MusicEntry e; P.entryAt(0, e); EXPECT(e.isDir && !strcmp(e.name, "Albums"), "folders sort first"); }
  EXPECT(index_of(".hidden") < 0 && index_of("._resource.mp3") < 0 && index_of("notes.txt") < 0, "filtered names");
  shot("mu02_root");
  EXPECT(press("Empty") && on_screen("No music"), "empty folder says No music"); shot("mu03_empty");
  EXPECT(press("Empty") && on_screen("Albums"), "the folder row goes back up");
  browse("../.."); EXPECT(P.entryCount() == 0, "a '..' path lists nothing"); browse("");
  EXPECT(press("Many"), "open a folder with 450 files");
  EXPECT(P.entryCount() == 450 && on_screen("Track 000") && on_screen("Track 019") && !on_screen("Track 020") && on_screen("More (430 left)"), "first page is 20 rows");
  { MusicEntry e; bool sorted = true; for (int i = 0; i < 450; i++) { char w[64]; snprintf(w, sizeof w, "Track %03d.mp3", i); if (!P.entryAt(i, e) || strcmp(e.name, w)) sorted = false; } EXPECT(sorted, "all 450 listed, sorted"); }
  shot("mu04_page1");
  EXPECT(press("More (430"), "next page"); EXPECT(on_screen("Track 020") && !on_screen("Track 019") && on_screen("Previous page"), "second page");
  EXPECT(press("Previous page") && on_screen("Track 000"), "previous page");
  browse("");

  printf("== titles\n");
  { struct { const char* file; const char* title; const char* artist; int secs; int rate; int hz; } t[] = {
      {"a_cd.mp3", "Blue Hour", "The Testers", 8, 44100, 440}, {"b_dvd.mp3", "Caf\xc3\xa9 Noir", "Zo\xc3\xab", 6, 48000, 1000},
      {"c_voice.mp3", "c_voice", "", 5, 16000, 300}, {"d_old.mp3", "Old Tag", "V1", 3, 44100, 600},
      {"e_utf16.mp3", "\xc3\x9c" "ber \xc3\xb1", "", 3, 44100, 500}};
    P.setRepeat(MusicRepeat::One);
    for (auto& x : t) {
      play(x.file); sink.underruns = 0;
      MusicStatus s = S();
      EXPECT(!strcmp(s.title, x.title), x.file);
      EXPECT(!strcmp(s.artist, x.artist), "artist");
      EXPECT(s.state == MusicState::Playing && sink.lastStartRate == x.rate, "sink runs at the file's rate");
      EXPECT(abs((int)s.durMs - x.secs * 1000) < 250, "duration");
      run(1500);
      printf("  %-12s %5d Hz  dur %u ms  pos %u ms  heard %.0f Hz\n", x.file, sink.rate, (unsigned)S().durMs, (unsigned)S().posMs, freq(sink.l, x.rate, x.rate / 2, x.rate / 2));
      EXPECT(fabs(freq(sink.l, x.rate, x.rate / 2, x.rate / 2) - x.hz) < x.hz * 0.01, "the right tone comes out (L)");
      EXPECT(sink.l == sink.r, "both channels carry it (mono is doubled)");
      EXPECT(S().posMs > 1200 && S().posMs < 1900, "position follows what was heard");
      EXPECT(sink.underruns == 0, "no underrun");
    }
    P.setRepeat(MusicRepeat::Off); }

  printf("== end of track, order, repeat\n");
  play("d_old.mp3"); run(3300);
  EXPECT(!strcmp(S().title, "\xc3\x9c" "ber \xc3\xb1") && S().state == MusicState::Playing, "the next file starts by itself");
  { size_t n = sink.l.size(); EXPECT(n > 3 * 44100, "the whole first track was played out before the switch"); }
  run(3500); EXPECT(S().state == MusicState::Stopped && !S().hasTrack && !sink.running && P.idle(), "end of the list: stopped, speaker released");
  P.setRepeat(MusicRepeat::All); play("e_utf16.mp3"); run(3400);
  EXPECT(!strcmp(S().title, "Blue Hour") && S().track == 1, "repeat all wraps to the first file");
  P.setRepeat(MusicRepeat::One); play("d_old.mp3"); run(7000);
  EXPECT(!strcmp(S().title, "Old Tag"), "repeat one stays"); P.next(); run(40);
  EXPECT(strcmp(S().title, "Old Tag") != 0, "Next still moves with repeat one");
  P.setRepeat(MusicRepeat::Off);
  play("c_voice.mp3"); run(100); P.next(); run(100); EXPECT(!strcmp(S().title, "Old Tag"), "next");
  P.prev(); run(100); EXPECT(!strcmp(S().title, "c_voice"), "prev early in a track goes back");
  run(3400); P.prev(); run(100); EXPECT(!strcmp(S().title, "c_voice") && S().posMs < 500, "prev later restarts the track");

  printf("== shuffle\n");
  browse("Many"); P.setShuffle(true); play("Track 007.mp3");
  EXPECT(!strcmp(S().title, "Track 007") && S().tracks == 450, "shuffle starts with the chosen file");
  { std::vector<std::string> seen{S().title}; bool dup = false; int inOrder = 0;
    for (int i = 0; i < 449; i++) { P.next(); run(8); std::string t = S().title; for (auto& s : seen) if (s == t) dup = true;
      int a = atoi(seen.back().c_str() + 6), b = atoi(t.c_str() + 6); if (b == a + 1) inOrder++; seen.push_back(t); }
    EXPECT(!dup && seen.size() == 450, "every file exactly once"); EXPECT(inOrder < 20, "not in file order"); }
  P.setShuffle(false); run(8); { int a = atoi(S().title + 6); P.next(); run(8); EXPECT(atoi(S().title + 6) == a + 1, "shuffle off: file order from here"); }

  printf("== seek, pause\n");
  browse(""); play("a_cd.mp3"); P.seekPermille(750); run(400);
  EXPECT(S().posMs >= 6000 && S().posMs < 6700, "seek CBR");
  play("b_dvd.mp3"); P.seekPermille(500); run(400); EXPECT(S().posMs >= 3000 && S().posMs < 3700, "seek VBR");
  run(3500); EXPECT(!strcmp(S().title, "c_voice"), "after a seek the track still ends where it should");
  play("a_cd.mp3"); run(1000); P.toggle(); run(40);
  EXPECT(S().state == MusicState::Paused && !sink.running, "pause stops the output");
  { uint32_t p = S().posMs; size_t n = sink.l.size(); run(5000); EXPECT(S().posMs == p && sink.l.size() == n, "nothing moves while paused");
    P.toggle(); run(500); EXPECT(S().state == MusicState::Playing && S().posMs >= p + 300, "resume continues"); }
  P.setVolume(35); run(20); EXPECT(sink.volume == 35 && S().volume == 35, "volume reaches the codec");
  P.savePrefs(); EXPECT(os_kv_get_u32("music", "vol", 0) == 35, "volume saved");

  printf("== holds: microphone and alerts\n");
  play("a_cd.mp3"); run(1000); sink.micBusy = true; sink.running = false; run(200);
  EXPECT(S().state == MusicState::Paused && (S().holds & MUSIC_HOLD_MIC) && !sink.running, "mic in use: held");
  { uint32_t p = S().posMs; run(3000); EXPECT(S().posMs == p, "position kept"); sink.micBusy = false; run(400);
    EXPECT(S().state == MusicState::Playing && S().posMs > p && !S().holds, "resumes when the mic is free"); }
  sink.micBusy = true; run(50); P.toggle(); run(50); sink.micBusy = false; run(300);
  EXPECT(S().state == MusicState::Paused && !sink.running, "paused by the user during a hold stays paused");
  sink.micBusy = true; run(50); browse(""); play("d_old.mp3"); run(300);
  EXPECT(S().hasTrack && sink.l.empty() && (S().holds & MUSIC_HOLD_MIC), "play pressed during recording waits");
  sink.micBusy = false; run(300); EXPECT(!sink.l.empty(), "then plays");
  play("a_cd.mp3"); run(500);
  os_countdown().set(2000); os_countdown().start(os_millis()); run(2600);
  EXPECT(on_top("Stop") && S().state == MusicState::Paused && (S().holds & MUSIC_HOLD_ALERT) && !sink.running, "a timer alert pauses the music");
  EXPECT(press_in(lv_layer_top(), "Stop"), "dismiss"); run(500);
  EXPECT(S().state == MusicState::Playing && sink.running, "music comes back after the alert");

  printf("== bad files\n");
  browse("Broken"); play("1_zeros.mp3"); run(100);
  EXPECT(S().hasTrack && S().track == 3, "files with no audio are skipped");
  run(2500); EXPECT(!strcmp(S().title, "4_good") || S().state == MusicState::Stopped, "a truncated file plays out, then the next");
  sh("mkdir -p " ROOT "/AllBad && head -c 300000 /dev/urandom > " ROOT "/AllBad/x.mp3 && printf ID3 > " ROOT "/AllBad/y.mp3");
  browse("AllBad"); play("x.mp3"); run(8000);
  EXPECT(S().state == MusicState::Stopped && !sink.running, "a folder of junk ends in Stopped");

  printf("== the app and the control centre\n");
  os_home(); run(600); launch(); browse(""); run(400);
  EXPECT(press("b_dvd") && on_screen("Caf\xc3\xa9 Noir") && on_screen("Zo\xc3\xab"), "tapping a file opens now playing");
  P.setRepeat(MusicRepeat::All); run(400); shot("mu05_playing");
  EXPECT(press(UX_I_PAUSE) && S().state == MusicState::Paused, "pause button");
  EXPECT(press(UX_I_PLAY) && S().state == MusicState::Playing, "play button");
  EXPECT(press(UX_I_NEXT) && !strcmp(S().title, "c_voice"), "next button");
  EXPECT(press(UX_I_PREV) && !strcmp(S().title, "Caf\xc3\xa9 Noir"), "prev button");
  EXPECT(press(UX_I_SHUFFLE) && S().shuffle, "shuffle button"); press(UX_I_SHUFFLE);
  EXPECT(press(UX_I_REPEAT) && S().repeat == MusicRepeat::One, "repeat button cycles");
  { drag(150, UX_TITLE_H + 113, 300, UX_TITLE_H + 113, 300); up(); run(300); EXPECT(S().posMs > 3000, "dragging the seek bar seeks"); }
  drag(200, UX_TITLE_H + 391, 340, UX_TITLE_H + 391, 300); up(); run(300); EXPECT(S().volume > 70, "volume slider");
  P.setRepeat(MusicRepeat::All);
  EXPECT(press(UX_I_LIST) && on_screen("Albums") && on_screen(S().title), "Files: list with the mini player");
  run(300); shot("mu06_mini");
  os_home(); run(600); EXPECT(S().state == MusicState::Playing, "keeps playing after leaving the app");
  launch(); EXPECT(on_screen(S().title) && !on_screen("Albums"), "reopening while playing shows now playing");
  os_lock_device(false); run(800);
  EXPECT(S().state == MusicState::Playing && !osSecurity.unlocked(), "keeps playing when the watch locks");
  P.setRepeat(MusicRepeat::One);
  { uint32_t p0 = S().posMs, s0 = S().serial; run(1000); EXPECT(S().posMs != p0 || S().serial != s0, "audio still moving"); }
  pull_down(); EXPECT(on_top(S().title), "control centre shows the track"); shot("mu07_control");
  EXPECT(press_in(lv_layer_top(), UX_I_PAUSE) && S().state == MusicState::Paused, "control centre pause");
  EXPECT(press_in(lv_layer_top(), UX_I_NEXT), "control centre next"); shot("mu08_control_paused");
  EXPECT(press_in(lv_layer_top(), UX_I_XMARK), "control centre close"); run(600);
  EXPECT(S().state == MusicState::Stopped && !S().hasTrack && !sink.running && !on_top(UX_I_NEXT), "close stops music and hides the row");
  drag(205, 300, 205, 10, 250); up(); run(800);

  printf("== card removed while playing\n");
  unlock(); launch(); press("a_cd"); run(500); EXPECT(S().state == MusicState::Playing, "playing");
  os_media_set_mounted(g_card = false); run(600);
  EXPECT(S().state == MusicState::Stopped && S().error == MusicError::NoCard && !sink.running && !S().hasTrack, "stops cleanly");
  EXPECT(on_screen("No card"), "app shows No card"); shot("mu09_removed");
  EXPECT(P.idle(), "player task may end");
  os_media_set_mounted(g_card = true); run(600); EXPECT(on_screen("Albums"), "reinsert: library is back");

  printf("\nmusic tests: %d passed, %d failed\n", g_ok, g_bad);
  return g_bad ? 1 : 0;
}
