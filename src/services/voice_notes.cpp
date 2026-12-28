#include "os/os_psram.h"
#include "os/voice_notes.h"
#include "os/os_storage.h"
#include "os/os_util.h"
#include "os/os_time.h"
#include "os/os_events.h"
#include "os/os_port.h"
#include "os/os_media.h"
#include "minimp3.h"
#include <dirent.h>
#include <time.h>
#include <unistd.h>
#include <sys/stat.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

OS_PSRAM_BSS VoiceNotes voiceNotes;
#define IDX_PATH "notes/index.bin"
#define MIN_SAMPLES (OS_VOICE_RATE * 4 / 10)           // < 0.4 s is a mis-tap, not a note
#define CV_FRAMES_PER_PASS 8

#if OS_DEVICE
#include <esp_vfs_fat.h>
extern "C" __attribute__((weak)) long long os_voice_sd_free() {
  uint64_t total = 0, freeBytes = 0;
  return esp_vfs_fat_info(OS_MEDIA_ROOT, &total, &freeBytes) == ESP_OK ? (long long)freeBytes : -1;
}
#else
extern "C" __attribute__((weak)) long long os_voice_sd_free() { return -1; }
#endif

namespace {
struct RecMark { uint16_t id; int64_t atLocal; char name[32]; };   // kv: a recording in progress
struct OsVoiceNoteV1 { uint16_t id; uint32_t bytes; uint16_t seconds; OsNoteStatus status; uint8_t fails; int64_t atLocal; };
struct CvDecode { mp3dec_t dec; uint8_t in[2048]; int16_t pcm[MINIMP3_MAX_SAMPLES_PER_FRAME]; };
struct VnLock {
  OsMutex* m;
  explicit VnLock(OsMutex* x) : m(x) { if (m) os_mutex_lock(m); }
  ~VnLock() { if (m) os_mutex_unlock(m); }
};
}

void VoiceNotes::legacyPath(char* out, size_t cap, uint16_t id) const { snprintf(out, cap, "@sd/VNOTES/%u.pcm", (unsigned)id); }
void VoiceNotes::pathFor(char* out, size_t cap, const OsVoiceNote& v) const {
  if (v.name[0]) snprintf(out, cap, "@mp3/VNOTES/%s", v.name); else legacyPath(out, cap, v.id);
}
// "2026-12-25_14-30-05.mp3" (watch local time); "<fallback>.mp3" if the clock is not set. Never an existing file.
void VoiceNotes::makeName(char* out, size_t cap, int64_t atLocal, const char* fallback) const {
  char stem[24];
  time_t t = (time_t)atLocal; struct tm tmv;
  if (atLocal > 946684800 && gmtime_r(&t, &tmv)) strftime(stem, sizeof stem, "%Y-%m-%d_%H-%M-%S", &tmv);
  else snprintf(stem, sizeof stem, "%s", fallback);
  snprintf(out, cap, "%s.mp3", stem);
  for (int k = 2; k < 100; k++) {
    char p[96]; snprintf(p, sizeof p, "@mp3/VNOTES/%s", out);
    if (!os_fs_exists(p)) break;
    snprintf(out, cap, "%s_%d.mp3", stem, k);
  }
}

void VoiceNotes::loadIndex() {
  _n = 0;
  uint8_t buf[8 + sizeof(OsVoiceNote) * OS_VOICE_MAX_NOTES];
  int n = os_fs_read(IDX_PATH, buf, sizeof buf);
  if (n < 5 || memcmp(buf, "VNI", 3) != 0 || (buf[3] != '1' && buf[3] != '2')) return;
  const size_t rec = buf[3] == '2' ? sizeof(OsVoiceNote) : sizeof(OsVoiceNoteV1);
  int cnt = buf[4]; if (cnt > OS_VOICE_MAX_NOTES) cnt = OS_VOICE_MAX_NOTES;
  if (n < 5 + (int)rec * cnt) return;
  memset(_notes, 0, sizeof _notes);
  for (int i = 0; i < cnt; i++) memcpy(&_notes[i], buf + 5 + i * rec, rec);     // V1 is a prefix of V2
  for (int i = 0; i < cnt; i++) _notes[i].name[sizeof _notes[i].name - 1] = 0;
  _n = cnt;
}
bool VoiceNotes::saveIndex() {
  uint8_t buf[8 + sizeof(OsVoiceNote) * OS_VOICE_MAX_NOTES];
  memcpy(buf, "VNI2", 4); buf[4] = (uint8_t)_n; memcpy(buf + 5, _notes, sizeof(OsVoiceNote) * _n);
  return os_fs_write_atomic(IDX_PATH, buf, 5 + sizeof(OsVoiceNote) * _n);
}
void VoiceNotes::insertNote(const OsVoiceNote& v) {
  if (_n >= OS_VOICE_MAX_NOTES) {                          // make room: oldest note the board already has
    int k = oldestAcked();                                 // (its MP3 file stays on the card)
    if (k < 0) k = _n - 1;
    memmove(&_notes[k], &_notes[k + 1], sizeof(OsVoiceNote) * (_n - k - 1)); _n--;
  }
  memmove(&_notes[1], &_notes[0], sizeof(OsVoiceNote) * _n); _n++;
  _notes[0] = v;
}
// Power was lost while recording: list what was synced to the card.
void VoiceNotes::recoverRecording() {
  RecMark m;
  if (!os_media_mounted() || os_kv_get("vnotes", "rec", &m, sizeof m) != (int)sizeof m) return;
  m.name[sizeof m.name - 1] = 0;
  char p[96]; snprintf(p, sizeof p, "@mp3/VNOTES/%s", m.name);
  long size = os_fs_size(p);
  if (size >= (long)(MIN_SAMPLES / OS_MP3_FRAME_SAMPLES * OS_MP3_FRAME_BYTES) && !find(m.id)) {
    OsVoiceNote v{m.id, (uint32_t)size, (uint16_t)(size / OS_VOICE_BYTES_PER_SEC), OsNoteStatus::Staged, 0, m.atLocal, ""};
    os_strlcpy(v.name, sizeof v.name, m.name);
    insertNote(v); saveIndex();
    os_logf("[voice] recovered interrupted note %u (%ld bytes)", (unsigned)m.id, size);
  } else if (size >= 0 && !find(m.id)) os_fs_remove(p);
  os_kv_del("vnotes", "rec");
}
OsVoiceNote* VoiceNotes::find(uint16_t id) { for (int i = 0; i < _n; i++) if (_notes[i].id == id) return &_notes[i]; return nullptr; }
int VoiceNotes::noteCount() const { VnLock l(_mx); return _n; }
bool VoiceNotes::noteAt(int i, OsVoiceNote* o) const { VnLock l(_mx); if (i < 0 || i >= _n) return false; *o = _notes[i]; return true; }

void VoiceNotes::setState(OsVoiceState s) {
  if (s == _st) return;
  _st = s; os_events_post(OS_EV_VOICE_STATE, (int32_t)s, _curId);
}

void VoiceNotes::enqueue(uint16_t id, bool front) {
  for (int i = 0; i < _np; i++) if (_pending[i] == id) return;
  if (_np >= OS_VOICE_MAX_NOTES) return;
  if (front) { memmove(&_pending[1], &_pending[0], sizeof(uint16_t) * _np); _pending[0] = id; }
  else _pending[_np] = id;
  _np++;
}
void VoiceNotes::dequeue(uint16_t id) {
  for (int i = 0; i < _np; i++) if (_pending[i] == id) { memmove(&_pending[i], &_pending[i + 1], sizeof(uint16_t) * (_np - i - 1)); _np--; return; }
}
void VoiceNotes::requeueFailed(bool all) {
  bool changed = false;
  for (int i = _n - 1; i >= 0; i--) {                              // oldest first
    OsVoiceNote& v = _notes[i];
    if (v.status != OsNoteStatus::Failed || (!all && v.fails >= OS_VOICE_MAX_AUTO)) continue;
    v.status = OsNoteStatus::Staged; enqueue(v.id); changed = true;
  }
  if (changed) saveIndex();
}
void VoiceNotes::storeNextId() { os_kv_set_u32("vnotes", "next", _nextId); }   // ids are not reused after delete + reboot
int VoiceNotes::oldestAcked() const {
  for (int i = _n - 1; i >= 0; i--) if (_notes[i].status == OsNoteStatus::Acked) return i;
  return -1;
}

void VoiceNotes::begin(VentunoLink* link, MicSource* mic) {
  if (!_mx) _mx = os_mutex_new();
  VnLock l(_mx);
  if (!_io) _io = (char*)os_alloc_bulk(OS_VOICE_IO_BYTES);
  if (!_frameBuf) _frameBuf = (int16_t*)os_alloc_bulk(OS_MP3_FRAME_SAMPLES * sizeof(int16_t));
  if (!_spk) _spk = os_voice_speaker();
  os_voice_play_stop(); _playId = 0;
  if (_rf) { fclose((FILE*)_rf); _rf = nullptr; }
  if (_enc) { mp3enc_close(_enc); _enc = nullptr; }
  if (_cvIn) { fclose((FILE*)_cvIn); _cvIn = nullptr; }
  if (_cvOut) { fclose((FILE*)_cvOut); _cvOut = nullptr; }
  if (_cvDec) { os_free_bulk(_cvDec); _cvDec = nullptr; }
  _cv = Cv::None; _cvFail = 0;
  closeUpload();
  _link = link; _mic = mic; _np = 0; _up = Up::None; _st = OsVoiceState::Idle; _err = OsVoiceError::None;
  _wasConn = false; _retryMs = os_millis(); _tries = 0;
  loadIndex();
  recoverRecording();
  uint16_t mx = 0;
  for (int i = 0; i < _n; i++) {
    if (_notes[i].id > mx) mx = _notes[i].id;
    if (_notes[i].status == OsNoteStatus::Uploading || _notes[i].status == OsNoteStatus::Failed) _notes[i].status = OsNoteStatus::Staged;   // interrupted / to retry
  }
  uint16_t stored = (uint16_t)os_kv_get_u32("vnotes", "next", 1);
  _nextId = stored > mx ? stored : (uint16_t)(mx + 1); if (_nextId == 0) _nextId = 1;
  for (int i = _n - 1; i >= 0; i--) if (_notes[i].status == OsNoteStatus::Staged) enqueue(_notes[i].id);   // oldest first
  scanLegacy();
}

bool VoiceNotes::startRecording() {
  VnLock l(_mx);
  if (_st == OsVoiceState::Recording) return false;
  if (!_mic) { _err = OsVoiceError::NoMic; return false; }
  if (_cv != Cv::None) { _err = OsVoiceError::Busy; return false; }
  if (!os_media_mounted() || !_frameBuf) { _err = OsVoiceError::NoStorage; return false; }   // never onto the vault partition
  if (_n >= OS_VOICE_MAX_NOTES && oldestAcked() < 0) { _err = OsVoiceError::ListFull; return false; }   // never drop unsent audio
  stopPlayback();
  _maxSamples = (uint32_t)OS_VOICE_MAX_SECONDS * OS_VOICE_RATE;
  long long freeBytes = os_voice_sd_free();
  if (freeBytes >= 0) {
    long long secs = (freeBytes - OS_VOICE_SD_RESERVE) / OS_VOICE_BYTES_PER_SEC;
    if (secs < 5) { _err = OsVoiceError::NoSpace; return false; }
    if (secs < OS_VOICE_MAX_SECONDS) _maxSamples = (uint32_t)secs * OS_VOICE_RATE;
  }
  if (_up != Up::None && _up != Up::WaitAck) abortUpload();           // the board would time out a paused stream anyway
  uint16_t id = _nextId;
  _recAt = os_time_local_seconds();
  os_fs_mkdirs("@mp3/VNOTES");
  char fallback[16]; snprintf(fallback, sizeof fallback, "note_%u", (unsigned)id);
  makeName(_recName, sizeof _recName, _recAt, fallback);
  snprintf(_recPath, sizeof _recPath, "@mp3/VNOTES/%s", _recName);
  if (!(_enc = mp3enc_open(OS_VOICE_RATE))) { _err = OsVoiceError::NoStorage; setState(idleState()); return false; }
  char full[160];
  FILE* f = os_fs_path(full, sizeof full, _recPath) ? fopen(full, "wb") : nullptr;
  if (!f) { mp3enc_close(_enc); _enc = nullptr; _err = OsVoiceError::NoStorage; setState(idleState()); return false; }
  if (_io) setvbuf(f, _io, _IOFBF, OS_VOICE_IO_BYTES);
  RecMark m{}; m.id = id; m.atLocal = _recAt; os_strlcpy(m.name, sizeof m.name, _recName);
  os_kv_set("vnotes", "rec", &m, sizeof m);
  if (!_mic->start()) { fclose(f); os_fs_remove(_recPath); os_kv_del("vnotes", "rec"); mp3enc_close(_enc); _enc = nullptr; _err = OsVoiceError::NoMic; setState(idleState()); return false; }
  _curId = id; _nextId++; if (_nextId == 0) _nextId = 1;
  storeNextId();
  _rf = f; _bytes = 0; _samples = 0; _fill = 0; _sinceSync = 0; _encUs = 0; _level = 0; _peak = 0; _err = OsVoiceError::None;
  setState(OsVoiceState::Recording);
  return true;
}

bool VoiceNotes::encodeFrame(Mp3Encoder* e, int16_t* pcm, void* f) {
  int n = 0;
  uint64_t t0 = mp3_micros();
  const uint8_t* out = mp3enc_frame(e, pcm, &n);
  _encUs += mp3_micros() - t0;
  return n <= 0 || fwrite(out, 1, (size_t)n, (FILE*)f) == (size_t)n;
}

bool VoiceNotes::writeAudio(const int16_t* s, int n) {
  uint32_t room = _maxSamples - _samples;
  if ((uint32_t)n > room) n = (int)room;
  if (n <= 0) return true;
  int peak = 0;
  for (int i = 0; i < n; i++) { int v = s[i] < 0 ? -s[i] : s[i]; if (v > peak) peak = v; }
  _level = peak * 100 / 32768; if (peak > _peak) _peak = peak;
  for (int done = 0; done < n; ) {
    int take = OS_MP3_FRAME_SAMPLES - _fill < n - done ? OS_MP3_FRAME_SAMPLES - _fill : n - done;
    memcpy(_frameBuf + _fill, s + done, (size_t)take * 2);
    _fill += take; done += take; _samples += (uint32_t)take; _sinceSync += (uint32_t)take;
    if (_fill < OS_MP3_FRAME_SAMPLES) break;
    _fill = 0;
    if (!encodeFrame(_enc, _frameBuf, _rf)) { _err = OsVoiceError::WriteFailed; return false; }
    _bytes += OS_MP3_FRAME_BYTES;
  }
  if (_sinceSync >= OS_VOICE_SYNC_SAMPLES) {             // the directory entry gets the new length: survives a power cut
    _sinceSync = 0;
    if (fflush((FILE*)_rf) != 0 || fsync(fileno((FILE*)_rf)) != 0) { _err = OsVoiceError::WriteFailed; return false; }
  }
  return true;
}

void VoiceNotes::stopRecording() {
  VnLock l(_mx);
  if (_st != OsVoiceState::Recording) return;
  _mic->stop();
  int16_t s[256];
  for (int i = 0; i < 140 && _err == OsVoiceError::None; i++) {       // tail still in the ring buffer (<= 2 s)
    int n = _mic->read(s, 256);
    if (n <= 0 || !writeAudio(s, n)) break;
  }
  if (_err == OsVoiceError::None) {                                   // pad the last frame; silent frames push it out
    memset(_frameBuf + _fill, 0, (OS_MP3_FRAME_SAMPLES - _fill) * sizeof(int16_t));
    for (int k = 0; k < 1 + OS_MP3_TAIL_FRAMES && _err == OsVoiceError::None; k++) {
      if (!encodeFrame(_enc, _frameBuf, _rf)) _err = OsVoiceError::WriteFailed;
      memset(_frameBuf, 0, OS_MP3_FRAME_SAMPLES * sizeof(int16_t));
    }
  }
  if (_rf) { if (fclose((FILE*)_rf) != 0) _err = OsVoiceError::WriteFailed; _rf = nullptr; }
  size_t encRam = mp3enc_ram_bytes();
  mp3enc_close(_enc); _enc = nullptr;
  uint32_t samples = _samples; _samples = 0; _bytes = 0; _level = 0;
  long onDisk = os_fs_size(_recPath);
  if (onDisk < 0) onDisk = 0;
  unsigned audioMs = (unsigned)((uint64_t)samples * 1000 / OS_VOICE_RATE);
  os_logf("[voice] note %u: %ld bytes MP3, %u ms, peak %d/32767; encode %u ms CPU (%u.%u%% of one core), encoder RAM %u B, free internal %u B",
          (unsigned)_curId, onDisk, audioMs, _peak, (unsigned)(_encUs / 1000),
          audioMs ? (unsigned)(_encUs / 10 / audioMs) : 0, audioMs ? (unsigned)(_encUs / audioMs % 10) : 0,
          (unsigned)encRam, (unsigned)os_heap_free());
  OsVoiceState after = _err == OsVoiceError::WriteFailed ? OsVoiceState::Failed : idleState();
  os_kv_del("vnotes", "rec");
  if (samples < MIN_SAMPLES || onDisk < OS_MP3_FRAME_BYTES) { os_fs_remove(_recPath); setState(after); return; }
  OsVoiceNote v{_curId, (uint32_t)onDisk, (uint16_t)(samples / OS_VOICE_RATE), OsNoteStatus::Staged, 0, _recAt, ""};
  os_strlcpy(v.name, sizeof v.name, _recName);
  insertNote(v);
  saveIndex();
  enqueue(_curId);
  setState(after);
}

bool VoiceNotes::play(uint16_t id) {
  VnLock l(_mx);
  if (_st == OsVoiceState::Recording) return false;
  OsVoiceNote* n = find(id);
  if (!n || !n->name[0] || !os_media_mounted()) return false;
  char p[96], full[160]; pathFor(p, sizeof p, *n);
  if (!os_fs_path(full, sizeof full, p) || !os_voice_play_start(full, _spk)) return false;
  _playId = id;
  return true;
}
void VoiceNotes::stopPlayback() { os_voice_play_stop(); }
uint16_t VoiceNotes::playingId() const { return os_voice_play_busy() ? _playId : 0; }

// ── one-time PCM -> MP3 conversion ───────────────────────────────────────────
void VoiceNotes::scanLegacy() {
  _legacyN = 0;
  char dir[160]; if (!os_fs_path(dir, sizeof dir, "@sd/VNOTES")) return;
  DIR* d = opendir(dir); if (!d) return;
  while (struct dirent* e = readdir(d)) {
    unsigned id = 0; int end = 0;
    if (_legacyN >= OS_VOICE_MAX_LEGACY) break;
    const char* dot = strrchr(e->d_name, '.');
    if (!dot || (strcmp(dot, ".pcm") && strcmp(dot, ".PCM")) || sscanf(e->d_name, "%u%n", &id, &end) != 1 || e->d_name + end != dot || !id || id > 0xFFFF) continue;
    char p[96]; legacyPath(p, sizeof p, (uint16_t)id);
    if (os_fs_size(p) >= MIN_SAMPLES * 2) _legacy[_legacyN++] = (uint16_t)id;
  }
  closedir(d);
}

bool VoiceNotes::startConversion() {
  VnLock l(_mx);
  if (_st == OsVoiceState::Recording || _cv != Cv::None || !os_media_mounted() || !_frameBuf) return false;
  scanLegacy();
  if (!_legacyN) return false;
  if (_up != Up::None) abortUpload();
  _cv = Cv::Open; _cvI = 0; _cvFail = 0;
  setState(OsVoiceState::Idle);
  return true;
}

// Closes the current file. On success: rename into place, update the index, and only then delete the PCM.
void VoiceNotes::endConversionFile(bool ok) {
  if (_cvIn) { fclose((FILE*)_cvIn); _cvIn = nullptr; }
  if (_cvOut) { fclose((FILE*)_cvOut); _cvOut = nullptr; }
  if (_enc) { mp3enc_close(_enc); _enc = nullptr; }
  if (_cvDec) { os_free_bulk(_cvDec); _cvDec = nullptr; }
  uint16_t id = _legacy[_cvI];
  char part[96], dst[96], src[96], fp[160], fd[160];
  snprintf(part, sizeof part, "@mp3/VNOTES/%s.part", _cvName);
  snprintf(dst, sizeof dst, "@mp3/VNOTES/%s", _cvName);
  legacyPath(src, sizeof src, id);
  if (ok) ok = os_fs_path(fp, sizeof fp, part) && os_fs_path(fd, sizeof fd, dst) && rename(fp, fd) == 0;
  if (ok) {
    OsVoiceNote* n = find(id);
    if (n && !n->name[0] && n->status != OsNoteStatus::Acked) {
      os_strlcpy(n->name, sizeof n->name, _cvName); n->bytes = _cvBytes;
      if (n->status == OsNoteStatus::Staged) { dequeue(id); enqueue(id); }
    } else if (_n < OS_VOICE_MAX_NOTES) {               // a .pcm the list does not know (interrupted recording)
      if (n) { id = _nextId++; if (_nextId == 0) _nextId = 1; storeNextId(); }
      OsVoiceNote v{id, _cvBytes, (uint16_t)(_cvSamples / OS_VOICE_RATE), OsNoteStatus::Staged, 0, 0, ""};
      os_strlcpy(v.name, sizeof v.name, _cvName);
      insertNote(v); enqueue(id);
    }                                                    // list full: the MP3 is kept on the card, unlisted
    ok = saveIndex();
  }
  if (ok) os_fs_remove(src);
  else { _cvFail++; os_fs_remove(part); os_logf("[voice] conversion of %s failed, original kept", src); }
  _cvI++;
  _cv = Cv::Open;
}

void VoiceNotes::pumpConversion() {
  char part[96], full[160];
  if (_cv == Cv::Open) {
    if (_cvI >= _legacyN || !os_media_mounted()) {
      _cv = Cv::None; scanLegacy();
      os_logf("[voice] conversion finished, %d failed", _cvFail);
      return;
    }
    uint16_t id = _legacy[_cvI];
    char src[96], sf[160]; legacyPath(src, sizeof src, id);
    OsVoiceNote* n = find(id);
    char fallback[16]; snprintf(fallback, sizeof fallback, "old_%u", (unsigned)id);
    os_fs_mkdirs("@mp3/VNOTES");
    makeName(_cvName, sizeof _cvName, n && !n->name[0] ? n->atLocal : 0, fallback);
    snprintf(part, sizeof part, "@mp3/VNOTES/%s.part", _cvName);
    _cvSamples = _cvBytes = _cvCrc = 0;
    if (os_fs_path(sf, sizeof sf, src) && os_fs_path(full, sizeof full, part)) {
      _cvIn = fopen(sf, "rb");
      _cvOut = fopen(full, "wb");
    }
    _enc = mp3enc_open(OS_VOICE_RATE);
    if (!_cvIn || !_cvOut || !_enc) { endConversionFile(false); return; }
    _cv = Cv::Encode;
    return;
  }
  if (_cv == Cv::Encode) {
    for (int k = 0; k < CV_FRAMES_PER_PASS; k++) {
      size_t got = fread(_frameBuf, 2, OS_MP3_FRAME_SAMPLES, (FILE*)_cvIn);
      bool last = got < OS_MP3_FRAME_SAMPLES;
      if (ferror((FILE*)_cvIn)) { endConversionFile(false); return; }
      memset(_frameBuf + got, 0, (OS_MP3_FRAME_SAMPLES - got) * 2);
      _cvSamples += (uint32_t)got;
      for (int pad = 0; pad < (last ? 1 + OS_MP3_TAIL_FRAMES : 1); pad++) {
        int n = 0;
        const uint8_t* out = mp3enc_frame(_enc, _frameBuf, &n);
        if (n > 0 && fwrite(out, 1, (size_t)n, (FILE*)_cvOut) != (size_t)n) { endConversionFile(false); return; }
        if (n > 0) { _cvCrc = os_crc32(out, (size_t)n, _cvCrc); _cvBytes += (uint32_t)n; }
        if (last) memset(_frameBuf, 0, OS_MP3_FRAME_SAMPLES * 2);
      }
      if (!last) continue;
      // verify what is really on the card: close, reopen, compare CRC and decode every frame
      bool closed = fclose((FILE*)_cvOut) == 0; _cvOut = nullptr;
      fclose((FILE*)_cvIn); _cvIn = nullptr;
      mp3enc_close(_enc); _enc = nullptr;
      snprintf(part, sizeof part, "@mp3/VNOTES/%s.part", _cvName);
      if (closed && os_fs_path(full, sizeof full, part)) _cvOut = fopen(full, "rb");
      _cvDec = os_alloc_bulk(sizeof(CvDecode));
      if (!_cvOut || !_cvDec) { endConversionFile(false); return; }
      mp3dec_init(&((CvDecode*)_cvDec)->dec);
      _cvReadCrc = _cvReadBytes = _cvDecoded = 0; _cvHave = 0;
      _cv = Cv::Verify;
      return;
    }
    return;
  }
  CvDecode& v = *(CvDecode*)_cvDec;
  for (int k = 0; k < CV_FRAMES_PER_PASS; k++) {
    size_t got = fread(v.in + _cvHave, 1, sizeof v.in - _cvHave, (FILE*)_cvOut);
    _cvReadCrc = os_crc32(v.in + _cvHave, got, _cvReadCrc); _cvReadBytes += (uint32_t)got; _cvHave += (int)got;
    mp3dec_frame_info_t info{};
    int n = _cvHave > 0 ? mp3dec_decode_frame(&v.dec, v.in, _cvHave, v.pcm, &info) : 0;
    if (info.frame_bytes <= 0) {                                        // done
      bool ok = !ferror((FILE*)_cvOut) && feof((FILE*)_cvOut) && _cvReadBytes == _cvBytes && _cvReadCrc == _cvCrc && _cvDecoded >= _cvSamples + OS_MP3_DELAY;
      endConversionFile(ok);
      return;
    }
    if (n > 0 && (info.hz != OS_VOICE_RATE || info.channels != 1)) { endConversionFile(false); return; }
    _cvDecoded += (uint32_t)n;
    _cvHave -= info.frame_bytes; memmove(v.in, v.in + info.frame_bytes, (size_t)_cvHave);
  }
}

void VoiceNotes::closeUpload() { if (_uf) { fclose((FILE*)_uf); _uf = nullptr; } _frameHeld = false; }

void VoiceNotes::abortUpload() {
  closeUpload();
  if (OsVoiceNote* n = find(_upId)) { n->status = OsNoteStatus::Staged; saveIndex(); enqueue(_upId, true); }
  _up = Up::None;
}

void VoiceNotes::startUpload(uint16_t id) {
  closeUpload();
  _upId = id; _up = Up::Prep; _seq = 0; _sent = 0; _crc = 0;
  _progressMs = _upStartMs = os_millis();
  bool ok; uint32_t stale; _link->takeVoiceAck(&ok, &stale);          // a verdict left over from an earlier stream
  if (OsVoiceNote* n = find(id)) { n->status = OsNoteStatus::Uploading; _total = n->bytes; saveIndex(); }
  setState(OsVoiceState::Uploading);
}

void VoiceNotes::finishUpload(OsNoteStatus st) {
  closeUpload();
  bool announce = true;
  if (OsVoiceNote* n = find(_upId)) {
    n->status = st;
    if (st != OsNoteStatus::Acked) { if (n->fails < 255) n->fails++; announce = st == OsNoteStatus::Refused || n->fails == 1; }   // one banner, not one per retry
    saveIndex();
  }
  if (st == OsNoteStatus::Acked) {
    uint32_t ms = os_millis() - _upStartMs;
    os_logf("[voice] note %u acked: %lu bytes in %lu ms", (unsigned)_upId, (unsigned long)_total, (unsigned long)ms);
    OsVoiceNote* n = find(_upId);
    if (!n || !n->name[0]) { char p[96]; legacyPath(p, sizeof p, _upId); os_fs_remove(p); scanLegacy(); }   // legacy PCM: free the vault partition; MP3 stays
  }
  _up = Up::None; _tries = 0;
  setState(st == OsNoteStatus::Acked ? OsVoiceState::Idle : OsVoiceState::Failed);
  if (st == OsNoteStatus::Acked) os_events_post(OS_EV_VOICE_SENT, (int32_t)_upId);
  else if (announce) os_events_post(OS_EV_VOICE_FAILED, (int32_t)_upId);
}

void VoiceNotes::pumpUpload() {
  if (!_link) return;
  uint32_t now = os_millis();
  bool conn = _link->connected();
  if (conn && !_wasConn) requeueFailed(true);
  _wasConn = conn;
  if (_up == Up::None) {
    if (!conn) return;
    if ((uint32_t)(now - _retryMs) >= OS_VOICE_RETRY_LATER_MS) { _retryMs = now; requeueFailed(false); }
    if (_np == 0) return;
    uint16_t id = _pending[0]; dequeue(id);
    if (!find(id)) return;
    _tries = 0; startUpload(id);
  }
  bool ackOk = false, got = false;
  if (_up == Up::WaitAck) { uint32_t id; got = _link->takeVoiceAck(&ackOk, &id) && id == _upId; }
  if (got && ackOk) { finishUpload(OsNoteStatus::Acked); return; }     // also if the link dropped right after the VACK
  if (!conn) { abortUpload(); setState(OsVoiceState::Idle); return; }  // the board lost the partial stream
  if (_up != Up::WaitAck && (uint32_t)(now - _progressMs) > OS_VOICE_STALL_MS) { finishUpload(OsNoteStatus::Failed); return; }

  uint8_t f[VL_MAX_WRITE];
  switch (_up) {
    case Up::Prep: {                      // VSTART announces CRC and chunk count: read the file once first, a slice per pass
      if (!_uf) {                                                       // check the file BEFORE announcing it to the board
        OsVoiceNote* n = find(_upId);
        if (!n) { finishUpload(OsNoteStatus::Failed); return; }
        char p[96], full[160]; pathFor(p, sizeof p, *n);
        if (os_fs_size(p) < (long)_total || !os_fs_path(full, sizeof full, p) || !(_uf = fopen(full, "rb"))) { finishUpload(OsNoteStatus::Failed); return; }
        if (_io) setvbuf((FILE*)_uf, _io, _IOFBF, OS_VOICE_IO_BYTES);
        _sent = 0; _crc = 0;
      }
      for (int i = 0; i < 40 && _sent < _total; i++) {
        size_t want = _total - _sent < sizeof f ? _total - _sent : sizeof f;
        if (fread(f, 1, want, (FILE*)_uf) != want) { finishUpload(OsNoteStatus::Failed); return; }
        _crc = os_crc32(f, want, _crc); _sent += (uint32_t)want;
      }
      _progressMs = now;
      if (_sent < _total) return;
      fseek((FILE*)_uf, 0, SEEK_SET); _sent = 0; _up = Up::Start;
    }
    // fallthrough
    case Up::Start: {
      OsVoiceNote* v = find(_upId);
      size_t n = vl_build_voice_start(f, sizeof f, _upId, OS_VOICE_RATE, (uint16_t)((_total + OS_VOICE_CHUNK_BYTES - 1) / OS_VOICE_CHUNK_BYTES), _crc,
                                     v && v->name[0] ? VL_VOICE_ENC_MP3 : VL_VOICE_ENC_PCM16);
      if (!_link->sendVoiceFrame(f, n)) return;
      _seq = 0; _sent = 0; _up = Up::Chunks; _progressMs = now;
    }
    // fallthrough
    case Up::Chunks: {
      for (int burst = 0; burst < OS_VOICE_BURST && (uint32_t)(os_millis() - now) < OS_VOICE_BURST_MS; burst++) {
        if (!_frameHeld) {
          if (_sent >= _total) break;
          uint8_t pcm[OS_VOICE_CHUNK_BYTES];
          size_t want = _total - _sent < OS_VOICE_CHUNK_BYTES ? _total - _sent : OS_VOICE_CHUNK_BYTES;
          size_t rd = fread(pcm, 1, want, (FILE*)_uf);
          if (rd != want) { finishUpload(OsNoteStatus::Failed); return; }       // card pulled / read error
          _frameLen = vl_build_voice_chunk(_frame, sizeof _frame, _upId, (uint16_t)_seq, pcm, rd);
          _sent += (uint32_t)rd; _frameHeld = true;
        }
        if (!_link->sendVoiceFrame(_frame, _frameLen)) return;                  // radio busy: hold this exact frame, retry next tick
        _frameHeld = false; _seq++; _progressMs = now;
      }
      if (_sent < _total || _frameHeld) return;
      _up = Up::End;
    }
    // fallthrough
    case Up::End: {
      size_t n = vl_build_voice_end(f, sizeof f, _upId, (uint16_t)_seq, _crc, _total);
      if (!_link->sendVoiceFrame(f, n)) return;
      closeUpload();
      _endMs = os_millis(); _up = Up::WaitAck;
      return;
    }
    case Up::WaitAck: {
      if (!got && (uint32_t)(os_millis() - _endMs) <= OS_VOICE_ACK_TIMEOUT_MS) return;
      if (_tries >= 1) { finishUpload(got ? OsNoteStatus::Refused : OsNoteStatus::Failed); return; }
      _tries++;                                                              // one retry
      if (!OS_CFG_VOICE_RETRY_SAME_ID) {                                     // roadmap behaviour: fresh id (file is renamed)
        uint16_t nid = _nextId;
        OsVoiceNote* nn = find(_upId);
        bool ok = nn != nullptr;
        if (ok && !nn->name[0]) {                                            // legacy PCM is named by id: rename it
          char a[96], b[96], fa[160], fb[160]; legacyPath(a, sizeof a, _upId); legacyPath(b, sizeof b, nid);
          ok = os_fs_path(fa, sizeof fa, a) && os_fs_path(fb, sizeof fb, b) && rename(fa, fb) == 0;
        }
        if (ok) {
          nn->id = nid; _upId = nid; _nextId++; if (_nextId == 0) _nextId = 1;
          storeNextId(); saveIndex(); scanLegacy();                          // a reboot must find the note
        }
      }
      closeUpload();
      _up = Up::Prep; _seq = 0; _sent = 0; _crc = 0; _progressMs = os_millis();
      return;
    }
    default: return;
  }
}

void VoiceNotes::service() {
  VnLock l(_mx);
  if (_st == OsVoiceState::Recording && _mic) {
    int16_t s[256];
    for (int i = 0; i < 8; i++) {                                     // catch up after a slow pass
      int n = _mic->read(s, 256);
      if (n <= 0) break;
      if (!writeAudio(s, n)) { stopRecording(); break; }              // SD full / pulled
      if (_samples >= _maxSamples) { stopRecording(); break; }               // 60 s, or the SD reserve reached
    }
  }
  os_voice_play_pump();
  if (_st == OsVoiceState::Recording) return;            // never upload while recording: both hit the SD card and the radio
  if (_cv != Cv::None) pumpConversion(); else pumpUpload();
}

bool VoiceNotes::retryNote(uint16_t id) {
  VnLock l(_mx);
  OsVoiceNote* n = find(id);
  if (!n || (n->status != OsNoteStatus::Failed && n->status != OsNoteStatus::Refused)) return false;
  n->status = OsNoteStatus::Staged; n->fails = 0; saveIndex(); enqueue(id);
  if (_st == OsVoiceState::Failed) setState(idleState());
  return true;
}

bool VoiceNotes::deleteNote(uint16_t id) {
  VnLock l(_mx);
  if (_up != Up::None && _upId == id) return false;
  OsVoiceNote* n = find(id); if (!n) return false;
  bool acked = n->status == OsNoteStatus::Acked;
  if (_cv != Cv::None) return false;
  if (playingId() == id) stopPlayback();
  char p[96]; pathFor(p, sizeof p, *n); os_fs_remove(p);
  int idx = (int)(n - _notes);
  memmove(&_notes[idx], &_notes[idx + 1], sizeof(OsVoiceNote) * (_n - idx - 1)); _n--;
  dequeue(id);
  saveIndex();
  scanLegacy();
  if (acked && _link) { char op[64]; snprintf(op, sizeof op, "{\"op\":\"voice.delete\",\"id\":\"v%u\"}", (unsigned)id); _link->op(op); }
  return true;
}

int VoiceNotes::unsentCount() const { VnLock l(_mx); int n = 0; for (int i = 0; i < _n; i++) if (_notes[i].status != OsNoteStatus::Acked) n++; return n; }
