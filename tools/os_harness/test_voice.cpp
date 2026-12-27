// Voice recorder / upload failure-path tests (host). Build and run: make -f Makefile.voice run
#include "os/os_util.h"
#include "os/os_events.h"
#include "os/os_storage.h"
#include "os/voice_notes.h"
#include "os/os_unlock.h"
#include "os/os_security.h"
#include "os/os_media.h"
#include "minimp3.h"
#include <math.h>
#include <signal.h>
#include <sys/resource.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <vector>
#include <string>

extern uint32_t g_os_ms;
static int g_fail = 0, g_pass = 0;
#define CHECK(c) do { if (c) g_pass++; else { g_fail++; printf("  FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); } } while (0)

struct FakeT : VlTransport {
  bool conn = true, stuck = false; std::vector<std::vector<uint8_t>> voice; std::string ops;
  bool connected() override { return conn; }
  bool notifyAck(const uint8_t*, size_t) override { return true; }
  bool notifyOps(const uint8_t* d, size_t n) override { ops.append((const char*)d, n); return true; }
  bool notifyVoice(const uint8_t* d, size_t n) override { if (stuck) return false; voice.emplace_back(d, d + n); return true; }
};
struct Mic : MicSource {
  int left = 0; bool on = false, fail = false;
  bool start() override { if (fail) return false; on = true; return true; }
  int read(int16_t* o, int mx) override { int n = left < mx ? left : mx; for (int i = 0; i < n; i++) o[i] = (i & 8) ? 9000 : -9000; left -= n; return n; }
  void stop() override { on = false; }
};
static long long g_sdFree = -1;
extern "C" long long os_voice_sd_free() { return g_sdFree; }
static FakeT T; static Mic mic; static VentunoLink& L = ventunoLink; static VoiceNotes& V = voiceNotes;

static void fresh() {
  system("rm -rf /tmp/osfs_v && mkdir -p /tmp/osfs_v/lfs /tmp/osfs_v/sd/VNOTES /tmp/osfs_v/mp3/VNOTES");
  os_fs_set_media_root("/tmp/osfs_v/mp3"); os_media_set_mounted(true);
  os_fs_set_root("/tmp/osfs_v/lfs"); os_fs_set_sd_root("/tmp/osfs_v/sd");
  T = FakeT(); mic = Mic(); L.begin(&T, "7"); V.begin(&L, &mic);
}
static void tick(int n = 1) { for (int i = 0; i < n; i++) { V.service(); g_os_ms += 10; } }
static uint16_t record(int seconds) {
  mic.left = OS_VOICE_RATE * seconds; if (!V.startRecording()) return 0;
  while (mic.left > 0 && V.state() == OsVoiceState::Recording) tick();
  uint16_t id = V.currentId(); V.stopRecording(); return id;
}
static OsVoiceNote note(uint16_t id) { OsVoiceNote v{}; for (int i = 0; i < V.noteCount(); i++) { V.noteAt(i, &v); if (v.id == id) return v; } return OsVoiceNote{}; }
static bool sent(uint8_t op) { for (auto& f : T.voice) if (f[0] == op) return true; return false; }
// the CRC of the file is computed over a few ticks before VSTART goes out
static void toStart() { for (int i = 0; i < 100 && !sent(VL_OP_VSTART); i++) tick(); }
static void toEnd() { for (int i = 0; i < 3000 && !sent(VL_OP_VEND); i++) tick(); }
static void ack(uint16_t id, bool ok) { uint8_t a[6] = {VL_OP_VACK, (uint8_t)ok, (uint8_t)id, (uint8_t)(id >> 8), 0, 0}; L.rxVoiceCtl(a, 6); L.service(); tick(); }
static void untilFailed() { for (int i = 0; i < 5000 && V.state() != OsVoiceState::Failed; i++) tick(); }
static std::string path(uint16_t id) { OsVoiceNote v = note(id); return std::string("@mp3/VNOTES/") + v.name; }
static std::string slurp(const std::string& rel) { long n = os_fs_size(rel.c_str()); if (n <= 0) return ""; std::string s((size_t)n, 0); os_fs_read(rel.c_str(), &s[0], (size_t)n); return s; }
// decodes a whole file; returns samples, or -1 if any frame is not 16 kHz mono
static long decoded(const std::string& rel, std::vector<int16_t>* out = nullptr) {
  std::string f = slurp(rel); static mp3dec_t d; mp3dec_init(&d); size_t off = 0; long total = 0; int16_t pcm[MINIMP3_MAX_SAMPLES_PER_FRAME];
  while (off < f.size()) { mp3dec_frame_info_t i{}; int n = mp3dec_decode_frame(&d, (const uint8_t*)f.data() + off, (int)(f.size() - off), pcm, &i);
    if (i.frame_bytes <= 0) break; off += i.frame_bytes; if (n > 0 && (i.hz != 16000 || i.channels != 1)) return -1; total += n; if (out) out->insert(out->end(), pcm, pcm + n); }
  return total;
}
// power of one frequency (Goertzel), as a fraction of the total power
static double tone_share(const std::vector<int16_t>& x, double hz) {
  double c = 2 * cos(2 * M_PI * hz / 16000), a = 0, b = 0, e = 0;
  for (int16_t v : x) { double s = v + c * a - b; b = a; a = s; e += (double)v * v; }
  return e > 0 ? 2 * (a * a + b * b - c * a * b) / (e * x.size()) : 0;
}
struct Spk : VoiceSpeaker { bool open = false; long samples = 0; bool begin() override { open = true; samples = 0; return true; }
  bool write(const int16_t*, int n) override { samples += n; return true; } void end() override { open = false; } };
static void writePcm(const std::string& rel, int seconds) {
  std::vector<int16_t> x(16000 * seconds); for (size_t i = 0; i < x.size(); i++) x[i] = (int16_t)(8000 * sin(2 * M_PI * 440 * i / 16000.0));
  os_fs_write_atomic(rel.c_str(), x.data(), x.size() * 2);
}
static void convert() { for (int i = 0; i < 5000 && V.converting(); i++) tick(); }

int main() {
  // 60 s note: auto-stops at the cap, mic off, whole stream acknowledged
  fresh(); mic.left = OS_VOICE_RATE * 70; CHECK(V.startRecording());
  for (int i = 0; i < 2000 && V.state() == OsVoiceState::Recording; i++) tick();
  { uint16_t id = V.currentId(); CHECK(!mic.on && note(id).seconds == 60 && note(id).bytes >= 60u * 4000 && note(id).bytes < 60u * 4000 + 1000);
    long n = decoded(path(id)); CHECK(n >= 60 * 16000 + OS_MP3_DELAY && n < 60 * 16000 + 5 * 576);
    mic.left = 0; toEnd(); CHECK(sent(VL_OP_VEND)); ack(id, true); CHECK(note(id).status == OsNoteStatus::Acked); }

  // SD card missing
  fresh(); system("rm -rf /tmp/osfs_v/mp3 && touch /tmp/osfs_v/mp3");
  CHECK(!V.startRecording() && V.lastError() == OsVoiceError::NoStorage && !mic.on && V.noteCount() == 0);

  // the vault shares the card: stop before the reserve is touched
  fresh(); g_sdFree = OS_VOICE_SD_RESERVE + OS_VOICE_BYTES_PER_SEC * 8; { uint16_t id = record(30); CHECK(note(id).seconds == 8 && !mic.on); }
  g_sdFree = OS_VOICE_SD_RESERVE; CHECK(!V.startRecording() && V.lastError() == OsVoiceError::NoSpace); g_sdFree = -1;

  // microphone fails: no file left behind
  fresh(); mic.fail = true; CHECK(!V.startRecording() && V.lastError() == OsVoiceError::NoMic && !os_fs_exists("@mp3/VNOTES/note_1.mp3"));

  // SD card full (writes go to /dev/full)
  fresh(); { signal(SIGXFSZ, SIG_IGN); rlimit old{}, lim{}; getrlimit(RLIMIT_FSIZE, &old); lim = old; lim.rlim_cur = 6000; setrlimit(RLIMIT_FSIZE, &lim);
    record(5); setrlimit(RLIMIT_FSIZE, &old); }
  CHECK(V.lastError() == OsVoiceError::WriteFailed && !mic.on && V.noteCount() == 1);       // the part that fitted is kept
  { OsVoiceNote v{}; V.noteAt(0, &v); CHECK(v.bytes <= 6000 && decoded(path(v.id)) > 0); }

  // no media partition: refuse, and never fall back to the vault partition
  fresh(); os_media_set_mounted(false); CHECK(!V.startRecording() && V.lastError() == OsVoiceError::NoStorage && !mic.on);

  // the file is real MP3 of what was recorded (the fake mic is a 1 kHz square wave)
  fresh(); { T.conn = false; uint16_t id = record(3); std::vector<int16_t> x; long n = decoded(path(id), &x);
    CHECK(n >= 48000 + OS_MP3_DELAY && n < 48000 + 5 * 576); x.resize(32000); CHECK(tone_share(x, 1000) > 0.6); CHECK(note(id).bytes == slurp(path(id)).size()); }

  // power lost mid-recording: what was synced is on the card, playable, and listed after the reboot
  fresh(); { T.conn = false; mic.left = OS_VOICE_RATE * 5; CHECK(V.startRecording()); while (mic.left > 0) tick();
    system("cp -r /tmp/osfs_v /tmp/osfs_cut");            // the card exactly as it is now: nothing closed
    system("rm -rf /tmp/osfs_v && mv /tmp/osfs_cut /tmp/osfs_v");
    V.begin(&L, &mic); CHECK(V.noteCount() == 1); OsVoiceNote v{}; V.noteAt(0, &v);
    CHECK(v.status == OsNoteStatus::Staged && v.seconds >= 3); CHECK(decoded(std::string("@mp3/VNOTES/") + v.name) >= 3 * 16000);
    V.begin(&L, &mic); CHECK(V.noteCount() == 1); }

  // upload: VSTART says MP3, the bytes are the file, and the file stays after the ACK
  fresh(); { uint16_t id = record(2); toEnd(); std::string sent_bytes;
    for (auto& f : T.voice) { if (f[0] == VL_OP_VSTART) CHECK(f[9] == VL_VOICE_ENC_MP3); if (f[0] == VL_OP_VCHUNK) sent_bytes.append((const char*)f.data() + 7, f.size() - 7); }
    CHECK(sent_bytes == slurp(path(id))); ack(id, true); CHECK(note(id).status == OsNoteStatus::Acked && os_fs_exists(path(id).c_str())); }

  // playback decodes the whole note to the speaker and releases it; stop and delete work mid-way
  fresh(); { Spk spk; V.setSpeaker(&spk); T.conn = false; uint16_t id = record(2);
    CHECK(V.play(id) && V.playingId() == id); tick(200); CHECK(!spk.open && V.playingId() == 0 && spk.samples >= 32000);
    CHECK(V.play(id)); tick(3); V.stopPlayback(); CHECK(!spk.open && V.playingId() == 0);
    CHECK(V.play(id)); CHECK(V.deleteNote(id)); CHECK(!spk.open);
    V.setSpeaker(nullptr); }

  // conversion of old .pcm notes: MP3 verified, then the original removed; index entry reused; then uploads as MP3
  fresh(); { T.conn = false; writePcm("@sd/VNOTES/1.pcm", 3); writePcm("@sd/VNOTES/7.pcm", 1);
    struct V1 { uint16_t id; uint32_t bytes; uint16_t seconds; OsNoteStatus status; uint8_t fails; int64_t atLocal; } old{1, 96000, 3, OsNoteStatus::Staged, 0, 0};
    uint8_t idx[5 + sizeof(V1)] = {'V', 'N', 'I', '1', 1}; memcpy(idx + 5, &old, sizeof old); os_fs_write_atomic("notes/index.bin", idx, sizeof idx);
    V.begin(&L, &mic); CHECK(V.noteCount() == 1 && V.legacyCount() == 2 && note(1).name[0] == 0);
    CHECK(V.startConversion()); CHECK(!V.startRecording() && V.lastError() == OsVoiceError::Busy); convert();
    CHECK(V.convertFailures() == 0 && V.legacyCount() == 0 && V.noteCount() == 2);
    CHECK(!os_fs_exists("@sd/VNOTES/1.pcm") && !os_fs_exists("@sd/VNOTES/7.pcm"));
    std::vector<int16_t> x; CHECK(decoded(path(1), &x) >= 48000 + OS_MP3_DELAY); x.resize(32000); CHECK(tone_share(x, 440) > 0.8);
    V.begin(&L, &mic); CHECK(note(1).name[0] && note(1).bytes == slurp(path(1)).size());
    T.conn = true; T.voice.clear(); toEnd(); CHECK(T.voice[0][0] == VL_OP_VSTART && T.voice[0][9] == VL_VOICE_ENC_MP3); }

  // conversion that cannot be written: the original stays
  fresh(); { T.conn = false; writePcm("@sd/VNOTES/3.pcm", 3); V.begin(&L, &mic);
    rlimit old{}, lim{}; getrlimit(RLIMIT_FSIZE, &old); lim = old; lim.rlim_cur = 6000; setrlimit(RLIMIT_FSIZE, &lim);
    CHECK(V.startConversion()); convert(); setrlimit(RLIMIT_FSIZE, &old);
    CHECK(V.convertFailures() == 1 && os_fs_size("@sd/VNOTES/3.pcm") == 96000 && V.legacyCount() == 1); }

  // file vanished before upload: nothing is announced to the board
  fresh(); { T.conn = false; uint16_t id = record(1); os_fs_remove(path(id).c_str()); T.conn = true; tick(5);
    CHECK(note(id).status == OsNoteStatus::Failed && T.voice.empty()); }

  // link drop mid-upload: note goes back to "waiting", can be deleted, resumes from VSTART
  fresh(); { uint16_t id = record(5); tick(); T.conn = false; tick(); CHECK(note(id).status == OsNoteStatus::Staged && V.state() == OsVoiceState::Idle);
    T.voice.clear(); T.conn = true; toStart(); CHECK(!T.voice.empty() && T.voice[0][0] == VL_OP_VSTART); T.conn = false; tick(); CHECK(V.deleteNote(id)); }

  // VACK arrives, then the link drops before it is processed: still acknowledged
  fresh(); { uint16_t id = record(1); toEnd(); T.conn = false; ack(id, true); CHECK(note(id).status == OsNoteStatus::Acked); }

  // radio never accepts a frame: fails instead of "Sending" for ever
  fresh(); { T.stuck = true; uint16_t id = record(1); untilFailed(); CHECK(note(id).status == OsNoteStatus::Failed); }

  // Failed is retried: by timer, and on reconnect (the id changes when OS_CFG_VOICE_RETRY_SAME_ID=0)
  fresh(); { record(1); untilFailed(); OsVoiceNote v; V.noteAt(0, &v); CHECK(v.status == OsNoteStatus::Failed && v.fails == 1);
    T.voice.clear(); g_os_ms += OS_VOICE_RETRY_LATER_MS; toStart(); CHECK(sent(VL_OP_VSTART));
    untilFailed(); T.conn = false; tick(); T.voice.clear(); T.conn = true; toStart(); CHECK(sent(VL_OP_VSTART)); }

  // the timer gives up after OS_VOICE_MAX_AUTO rounds; a tap (retryNote) still works
  fresh(); { record(1); untilFailed();
    for (int r = 1; r < OS_VOICE_MAX_AUTO; r++) { g_os_ms += OS_VOICE_RETRY_LATER_MS; tick(); untilFailed(); }
    OsVoiceNote v; V.noteAt(0, &v); T.voice.clear(); g_os_ms += OS_VOICE_RETRY_LATER_MS; tick(5); CHECK(T.voice.empty());
    CHECK(V.retryNote(v.id)); toStart(); CHECK(sent(VL_OP_VSTART)); }

  // board says no twice: Refused, not retried by itself
  fresh(); { uint16_t id = record(1);
    const std::string first = path(id);
    toEnd(); uint16_t cur = id; ack(cur, false); T.voice.clear(); toEnd();
    OsVoiceNote v; V.noteAt(0, &v); cur = v.id;
#if OS_CFG_VOICE_RETRY_SAME_ID
    CHECK(cur == id);
#else
    CHECK(cur != id && path(cur) == first && os_fs_exists(first.c_str()));   // the date-named file is not renamed
    V.begin(&L, &mic); CHECK(note(cur).bytes > 0);      // reboot during the retry: index matches the renamed file
    T.voice.clear(); toEnd(); ack(cur, false); T.voice.clear(); toEnd();
    V.noteAt(0, &v); cur = v.id;
#endif
    ack(cur, false); CHECK(note(cur).status == OsNoteStatus::Refused); T.voice.clear(); g_os_ms += OS_VOICE_RETRY_LATER_MS; tick(5); CHECK(T.voice.empty()); }

  // reboot mid-upload
  fresh(); { uint16_t id = record(5); tick(); CHECK(note(id).status == OsNoteStatus::Uploading);
    V.begin(&L, &mic); T.voice.clear(); toEnd(); CHECK(T.voice[0][0] == VL_OP_VSTART); ack(id, true); CHECK(note(id).status == OsNoteStatus::Acked); }

  // recording while uploading: upload restarts afterwards, state is not lost
  fresh(); { uint16_t a = record(5); tick(); uint16_t b = record(1); CHECK(a && b); T.voice.clear(); toEnd();
    CHECK(T.voice[0][0] == VL_OP_VSTART && T.voice[0][1] == (uint8_t)a); }

  // ids are not reused after delete + reboot
  fresh(); { T.conn = false; uint16_t a = record(1); CHECK(V.deleteNote(a)); V.begin(&L, &mic); CHECK(record(1) > a); }

  // full list: unsent notes are never evicted
  fresh(); { T.conn = false; uint16_t first = 0; for (int i = 0; i < OS_VOICE_MAX_NOTES; i++) { uint16_t id = record(1); if (!i) first = id; }
    CHECK(V.noteCount() == OS_VOICE_MAX_NOTES); CHECK(!V.startRecording() && V.lastError() == OsVoiceError::ListFull);
    T.conn = true; toEnd(); ack(first, true); CHECK(note(first).status == OsNoteStatus::Acked);
    T.conn = false; tick(); CHECK(record(1) != 0 && V.noteCount() == OS_VOICE_MAX_NOTES && note(first).id == 0 && V.unsentCount() == OS_VOICE_MAX_NOTES); }

#if OS_CFG_UNLOCK_VOICE
  // unlock chain: a second begin() while listening stops the engine first
  { struct E : OsVoiceEngine { int starts = 0, stops = 0; bool available() override { return true; }
      void startListening(uint32_t) override { starts++; } int poll() override { return 0; } void stop() override { stops++; } } e;
    struct V : OsSpeakerVerifier { bool enrolled() override { return true; } float score(const int16_t*, size_t) override { return 1; }
      float threshold() override { return 0; } bool enrollSample(const int16_t*, size_t) override { return true; }
      bool finishEnrollment() override { return true; } void erase() override {} } v;
    OsUnlockChain C; C.setVoiceEngine(&e); C.setSpeakerVerifier(&v); osSecurity.begin(); CHECK(osSecurity.setInitialPin("482915") == OsPinStatus::Ok); osSecurity.lockNow();
    os_kv_set("osvoice", "state", "V1\1\3", 4);                                  // voice unlock switched on
    C.begin(); CHECK(e.starts == 0); CHECK(C.submitPin("000000").status == OsPinStatus::Wrong && e.starts == 0);
    CHECK(C.submitPin("482915").status == OsPinStatus::Ok && e.starts == 1 && !osSecurity.unlocked());
    C.begin(); CHECK(e.stops == 1); C.submitPin("482915"); C.abort(); CHECK(e.starts == 2 && e.stops == 2 && !osSecurity.unlocked()); }
#endif
  printf("%d passed, %d failed\n", g_pass, g_fail);
  return g_fail ? 1 : 0;
}
