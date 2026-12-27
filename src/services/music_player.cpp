// Playback core: queue, order, decode pump, holds. See include/os/music_player.h for the threading rule.
#include "os/os_psram.h"
#include "os/music_player.h"
#include "os/os_storage.h"
#include <string.h>
#include <strings.h>
#include <dirent.h>
#include <stdlib.h>
#include <errno.h>
#include <sys/stat.h>


OS_PSRAM_BSS MusicPlayer musicPlayer;

bool MusicPlayer::Listing::alloc() {
  if (!pool) pool = (char*)os_alloc_bulk(MUSIC_NAME_POOL);
  if (!off) off = (uint32_t*)os_alloc_bulk(MUSIC_MAX_ENTRIES * sizeof(uint32_t));
  if (!isDir) isDir = (uint8_t*)os_alloc_bulk(MUSIC_MAX_ENTRIES);
  return pool && off && isDir;
}

void MusicPlayer::begin(MusicSink* sink, MusicDecoder* dec, const char* root, bool (*mounted)()) {
  OsLock l(_mx);
  _sink = sink; _dec = dec; _mounted = mounted ? mounted : os_media_mounted;
  snprintf(_root, sizeof _root, "%s", root);
  int v = (int)os_kv_get_u32("music", "vol", 60);
  _cur.volume = v > 100 ? 60 : v;
  _cur.shuffle = os_kv_get_u32("music", "shuffle", 0) != 0;
  uint32_t r = os_kv_get_u32("music", "repeat", 0);
  _cur.repeat = r <= 2 ? (MusicRepeat)r : MusicRepeat::Off;
  _rng = os_millis() | 1;
  _st = _cur;
  sink->setVolume(_cur.volume);
}

void MusicPlayer::savePrefs() {
  MusicStatus s = status();
  { OsLock l(_mx); if (!_prefsDirty) return; _prefsDirty = false; }
  os_kv_set_u32("music", "vol", (uint32_t)s.volume);
  os_kv_set_u32("music", "shuffle", s.shuffle ? 1 : 0);
  os_kv_set_u32("music", "repeat", (uint32_t)s.repeat);
}

// ── commands ────────────────────────────────────────────────────────────────
void MusicPlayer::post(Op op, int32_t arg, uint32_t gen) {
  {
    OsLock l(_mx);
    if (!_sink) return;
    // only the newest value matters for these
    if (op == Op::Volume || op == Op::Seek || op == Op::Browse)
      for (int i = 0; i < _ncmd; i++) if (_cmd[i].op == op) { _cmd[i].arg = arg; _cmd[i].gen = gen; goto kick; }
    if (_ncmd >= NCMD) return;
    _cmd[_ncmd++] = {op, arg, gen};
  }
kick:
  if (_kick) _kick();
}
void MusicPlayer::browse(const char* relDir) {
  { OsLock l(_mx); if (!_sink) return; snprintf(_wantDir, sizeof _wantDir, "%s", relDir ? relDir : ""); _listBusy = true; }
  post(Op::Browse);
}
void MusicPlayer::playEntry(int i, uint32_t gen) { post(Op::Play, i, gen); }
void MusicPlayer::toggle() { post(Op::Toggle); }
void MusicPlayer::play() { post(Op::Resume); }
void MusicPlayer::pause() { post(Op::Pause); }
void MusicPlayer::next() { post(Op::Next); }
void MusicPlayer::prev() { post(Op::Prev); }
void MusicPlayer::stop() { post(Op::Stop); }
void MusicPlayer::seekPermille(int pm) { post(Op::Seek, pm < 0 ? 0 : pm > 1000 ? 1000 : pm); }
void MusicPlayer::setVolume(int v) {
  v = v < 0 ? 0 : v > 100 ? 100 : v;
  { OsLock l(_mx); _st.volume = v; _prefsDirty = true; }
  post(Op::Volume, v);
}
void MusicPlayer::setShuffle(bool on) { { OsLock l(_mx); _st.shuffle = on; _prefsDirty = true; } post(Op::Shuffle, on); }
void MusicPlayer::setRepeat(MusicRepeat r) { { OsLock l(_mx); _st.repeat = r; _prefsDirty = true; } post(Op::Repeat, (int)r); }
void MusicPlayer::setHold(uint8_t bit, bool on) {
  OsLock l(_mx);
  _holdReq = on ? (uint8_t)(_holdReq | bit) : (uint8_t)(_holdReq & ~bit);
}
// ── readers ─────────────────────────────────────────────────────────────────
MusicStatus MusicPlayer::status() const { OsLock l(_mx); return _st; }
bool MusicPlayer::cardPresent() const { return _mounted && _mounted(); }
uint32_t MusicPlayer::listGen() const { OsLock l(_mx); return _listGen; }
bool MusicPlayer::listBusy() const { OsLock l(_mx); return _listBusy; }
bool MusicPlayer::listTruncated() const { OsLock l(_mx); return _list.truncated; }
int  MusicPlayer::entryCount() const { OsLock l(_mx); return _list.count; }
bool MusicPlayer::entryAt(int i, MusicEntry& out) const {
  OsLock l(_mx);
  if (i < 0 || i >= _list.count) return false;
  snprintf(out.name, sizeof out.name, "%s", _list.name(i)); out.isDir = _list.isDir[i];
  return true;
}
void MusicPlayer::listDir(char* out, size_t cap) const { OsLock l(_mx); snprintf(out, cap, "%s", _list.dir); }
bool MusicPlayer::idle() const { OsLock l(_mx); return _ncmd == 0 && _intent == MusicState::Stopped; }

// ── listing ─────────────────────────────────────────────────────────────────
namespace {
const char* s_pool; const uint32_t* s_off; const uint8_t* s_isDir;          // qsort context: only the player task sorts
int cmp_entry(const void* a, const void* b) {
  int x = *(const uint16_t*)a, y = *(const uint16_t*)b;
  if (s_isDir[x] != s_isDir[y]) return s_isDir[y] - s_isDir[x];               // folders first
  int c = strcasecmp(s_pool + s_off[x], s_pool + s_off[y]);
  return c ? c : strcmp(s_pool + s_off[x], s_pool + s_off[y]);
}
}

void MusicPlayer::doBrowse(const char* relDir) {
  Listing tmp;                                     // built without the lock, then swapped in
  bool ok = tmp.alloc();
  char path[MUSIC_PATH_MAX + 72];
  snprintf(path, sizeof path, "%s%s%s", _root, relDir[0] ? "/" : "", relDir);
  snprintf(tmp.dir, sizeof tmp.dir, "%s", relDir);
  DIR* d = ok && _mounted() && !strstr(relDir, "..") ? opendir(path) : nullptr;
  if (d) {
    struct dirent* e;
    while ((e = readdir(d)) != nullptr) {
      if (e->d_name[0] == '.') continue;
      bool dir = e->d_type == DT_DIR;
      if (e->d_type == DT_UNKNOWN) {
        char full[MUSIC_PATH_MAX + 72 + MUSIC_NAME_MAX]; struct stat st;
        snprintf(full, sizeof full, "%s/%s", path, e->d_name);
        dir = stat(full, &st) == 0 && S_ISDIR(st.st_mode);
      }
      if (dir ? !strcmp(e->d_name, "System Volume Information") : !mp3_is_mp3_name(e->d_name)) continue;
      size_t n = strlen(e->d_name) + 1;
      if (n > MUSIC_NAME_MAX) continue;
      if (tmp.count >= MUSIC_MAX_ENTRIES || tmp.used + n > MUSIC_NAME_POOL) { tmp.truncated = true; break; }
      memcpy(tmp.pool + tmp.used, e->d_name, n);
      tmp.off[tmp.count] = tmp.used; tmp.isDir[tmp.count] = dir; tmp.used += n; tmp.count++;
    }
    closedir(d);
    uint16_t* idx = (uint16_t*)os_alloc_bulk((tmp.count + 1) * sizeof(uint16_t));
    uint32_t* off = (uint32_t*)os_alloc_bulk((tmp.count + 1) * sizeof(uint32_t));
    uint8_t* isd = (uint8_t*)os_alloc_bulk(tmp.count + 1);
    if (idx && off && isd) {
      for (int i = 0; i < tmp.count; i++) idx[i] = (uint16_t)i;
      s_pool = tmp.pool; s_off = tmp.off; s_isDir = tmp.isDir;
      qsort(idx, tmp.count, sizeof *idx, cmp_entry);
      for (int i = 0; i < tmp.count; i++) { off[i] = tmp.off[idx[i]]; isd[i] = tmp.isDir[idx[i]]; }
      memcpy(tmp.off, off, tmp.count * sizeof *off); memcpy(tmp.isDir, isd, tmp.count);
    }
    os_free_bulk(idx); os_free_bulk(off); os_free_bulk(isd);
  }
  OsLock l(_mx);
  Listing old = _list;
  _list = tmp;
  os_free_bulk(old.pool); os_free_bulk(old.off); os_free_bulk(old.isDir);
  _listGen++;
  _listBusy = false;
  for (int i = 0; i < _ncmd; i++) if (_cmd[i].op == Op::Browse) _listBusy = true;
}

// ── queue and order ─────────────────────────────────────────────────────────
void MusicPlayer::buildOrder(int firstFile) {       // firstFile: entry index in _queue that should be current
  _norder = 0; _pos = 0;
  for (int i = 0; i < _queue.count; i++) if (!_queue.isDir[i]) _order[_norder++] = (uint16_t)i;
  if (_cur.shuffle && _norder > 1) {
    for (int i = _norder - 1; i > 0; i--) {
      _rng ^= _rng << 13; _rng ^= _rng >> 17; _rng ^= _rng << 5;
      int j = (int)(_rng % (uint32_t)(i + 1));
      uint16_t t = _order[i]; _order[i] = _order[j]; _order[j] = t;
    }
    for (int i = 0; i < _norder; i++) if (_order[i] == firstFile) { _order[i] = _order[0]; _order[0] = (uint16_t)firstFile; break; }
  } else {
    for (int i = 0; i < _norder; i++) if (_order[i] == firstFile) { _pos = i; break; }
  }
}

void MusicPlayer::startQueue(int entry) {
  if (entry < 0 || entry >= _list.count || _list.isDir[entry]) return;
  if (!_queue.alloc()) return;
  if (!_order) _order = (uint16_t*)os_alloc_bulk(MUSIC_MAX_ENTRIES * sizeof(uint16_t));
  if (!_order) return;
  closeTrack();
  _sink->flush();
  memcpy(_queue.pool, _list.pool, _list.used);
  memcpy(_queue.off, _list.off, _list.count * sizeof(uint32_t));
  memcpy(_queue.isDir, _list.isDir, _list.count);
  memcpy(_queue.dir, _list.dir, sizeof _queue.dir);
  _queue.count = _list.count; _queue.used = _list.used;
  buildOrder(entry);
  _intent = MusicState::Playing; _badInRow = 0;
  if (!openTrack(_pos)) advance(1, false);          // unreadable file: move on
}

void MusicPlayer::closeTrack() {
  if (_f) { fclose(_f); _f = nullptr; }
  _pcmFrames = _pcmOff = 0; _inLen = _inPos = 0; _eof = false;
}

bool MusicPlayer::openTrack(int pos) {
  closeTrack();
  if (pos < 0 || pos >= _norder) return false;
  _pos = pos;
  const char* name = _queue.name(_order[pos]);
  char path[MUSIC_PATH_MAX + 72 + MUSIC_NAME_MAX];
  snprintf(path, sizeof path, "%s%s%s/%s", _root, _queue.dir[0] ? "/" : "", _queue.dir, name);
  if (!_in) _in = (uint8_t*)os_alloc_bulk(MUSIC_IN_BYTES);
  if (!_pcm) _pcm = (int16_t*)os_alloc_bulk(MUSIC_PCM_FRAMES * 2 * sizeof(int16_t));
  if (!_in || !_pcm || !_dec->open()) { _cur.error = MusicError::NoAudio; return false; }
  _f = fopen(path, "rb");
  struct stat st;
  bool ok = _f && stat(path, &st) == 0 && mp3_read_meta(_f, (uint32_t)st.st_size, _meta)
            && fseek(_f, (long)_meta.audioStart, SEEK_SET) == 0;
  if (!ok) { if (_f) { fclose(_f); _f = nullptr; } _cur.error = MusicError::BadFile; return false; }
  _baseMs = 0; _samples = 0; _goodFrames = 0; _junk = 0;
  _cur.serial++; _cur.hasTrack = true; _cur.error = MusicError::None;
  if (_meta.title[0]) snprintf(_cur.title, sizeof _cur.title, "%s", _meta.title);
  else mp3_title_from_name(name, _cur.title, sizeof _cur.title);
  snprintf(_cur.artist, sizeof _cur.artist, "%s", _meta.artist);
  return true;
}

void MusicPlayer::stopNow(MusicError why) {
  closeTrack();
  if (_sink) { _sink->pause(); _sink->flush(); }
  _running = false; _sinkRate = 0;
  if (_dec) _dec->close();
  _intent = MusicState::Stopped;
  _cur.error = why; _cur.hasTrack = false; _cur.title[0] = _cur.artist[0] = 0;
  _cur.durMs = _cur.posMs = 0; _baseMs = 0; _samples = 0;
  _norder = 0; _pos = -1;
}

// dir +1 / -1. natural = the track played to its end (repeat-one applies).
void MusicPlayer::advance(int dir, bool natural) {
  if (!_norder) { stopNow(MusicError::None); return; }
  int p = _pos;
  for (int tries = 0; tries < _norder && tries < 20; tries++) {
    if (!(natural && _cur.repeat == MusicRepeat::One && tries == 0)) {
      p += dir;
      if (p >= _norder) {
        if (natural && _cur.repeat == MusicRepeat::Off) { stopNow(_badInRow ? MusicError::BadFile : MusicError::None); return; }
        if (_cur.shuffle) buildOrder(_order[_norder - 1]);    // a fresh order; do not repeat the last song first
        p = _cur.shuffle && _norder > 1 ? 1 : 0;
      }
      if (p < 0) p = _norder - 1;
    }
    if (openTrack(p)) return;
    _badInRow++;
    if (!_mounted()) { stopNow(MusicError::NoCard); return; }
    natural = false;
  }
  stopNow(MusicError::BadFile);
}

void MusicPlayer::seekTo(int pm) {
  if (!_f || !_meta.durationMs) return;
  if (pm > 995) pm = 995;
  uint32_t byte;
  if (_meta.hasToc) {
    int i = pm / 10; int a = _meta.toc[i], b = i < 99 ? _meta.toc[i + 1] : 256;
    byte = (uint32_t)((uint64_t)(a * 10 + (b - a) * (pm % 10)) * _meta.audioBytes / 2560);
  } else byte = (uint32_t)((uint64_t)_meta.audioBytes * pm / 1000);
  if (fseek(_f, (long)(_meta.audioStart + byte), SEEK_SET) != 0) return;
  _inLen = _inPos = 0; _eof = false; _pcmFrames = _pcmOff = 0; _junk = 0;
  _dec->open();                                     // drop the bit reservoir of the old position
  _sink->flush();
  _baseMs = (uint32_t)((uint64_t)_meta.durationMs * pm / 1000); _samples = 0;
}

void MusicPlayer::apply(const Cmd& c) {
  switch (c.op) {
    case Op::Browse: { char d[MUSIC_PATH_MAX]; { OsLock l(_mx); memcpy(d, _wantDir, sizeof d); } doBrowse(d); break; }
    case Op::Play: if (c.gen == _listGen) startQueue(c.arg); break;       // a stale tap on an old list is ignored
    case Op::Toggle: if (_intent != MusicState::Stopped) _intent = _intent == MusicState::Playing ? MusicState::Paused : MusicState::Playing; break;
    case Op::Resume: if (_intent != MusicState::Stopped) _intent = MusicState::Playing; break;
    case Op::Pause: if (_intent != MusicState::Stopped) _intent = MusicState::Paused; break;
    case Op::Next: if (_intent != MusicState::Stopped) { _sink->flush(); _badInRow = 0; advance(1, false); } break;
    case Op::Prev:
      if (_intent != MusicState::Stopped) {
        bool restart = _cur.posMs > 3000;
        _sink->flush(); _badInRow = 0;
        if (restart) openTrack(_pos); else advance(-1, false);
      }
      break;
    case Op::Stop: stopNow(MusicError::None); break;
    case Op::Seek: seekTo(c.arg); break;
    case Op::Volume: _cur.volume = c.arg; _sink->setVolume(c.arg); break;
    case Op::Shuffle:
      _cur.shuffle = c.arg != 0;
      if (_norder) buildOrder(_order[_pos]);
      break;
    case Op::Repeat: _cur.repeat = (MusicRepeat)c.arg; break;
  }
}

// ── decode ──────────────────────────────────────────────────────────────────
bool MusicPlayer::decodeNext() {
  for (int guard = 0; guard < 8; guard++) {
    int have = _inLen - _inPos;
    if (have < 1600 && !_eof) {                     // largest frame is 1441 bytes
      memmove(_in, _in + _inPos, have); _inPos = 0; _inLen = have;
      size_t n = fread(_in + have, 1, MUSIC_IN_BYTES - have, _f);
      _inLen += (int)n;
      if (ferror(_f)) { stopNow(MusicError::NoCard); return false; }    // card pulled, or unreadable
      if (n == 0) _eof = true;
      have = _inLen;
    }
    if (have < 4) return false;
    const uint8_t* p = _in + _inPos;
    Mp3Header h;
    if (!mp3_parse_header(p, h) || h.bytes > have) {
      if (_eof && mp3_parse_header(p, h) && h.bytes > have) return false;     // truncated last frame
      const uint8_t* s = (const uint8_t*)memchr(p + 1, 0xFF, have - 1);
      int skip = s ? (int)(s - p) : have;
      _inPos += skip; _junk += skip;
      if (_junk > 64 * 1024) { _eof = true; _inPos = _inLen; return false; }  // not audio: give up on this file
      continue;
    }
    MusicFrameInfo fi;
    bool ok = _dec->decode(p, h.bytes, _pcm, fi);
    _inPos += h.bytes;
    if (!ok || fi.samples <= 0 || fi.samples > MUSIC_PCM_FRAMES) continue;   // e.g. bit reservoir refill after a seek
    if (fi.channels == 1)                           // mono -> both slots, back to front
      for (int i = fi.samples - 1; i >= 0; i--) _pcm[2 * i] = _pcm[2 * i + 1] = _pcm[i];
    _rate = fi.rate; _pcmFrames = fi.samples; _pcmOff = 0; _junk = 0; _goodFrames++; _badInRow = 0;
    return true;
  }
  return true;                                      // still searching: yield, try again
}

// ── the pump ────────────────────────────────────────────────────────────────
uint32_t MusicPlayer::pump() {
  if (!_sink) return 100;
  for (;;) {
    Cmd c;
    { OsLock l(_mx); if (!_ncmd) break; c = _cmd[0]; memmove(_cmd, _cmd + 1, sizeof(Cmd) * (--_ncmd)); }
    apply(c);
    publish();
  }
  if (_intent != MusicState::Stopped && !_mounted()) stopNow(MusicError::NoCard);

  uint8_t holds;
  { OsLock l(_mx); holds = _holdReq; }
  if (_intent != MusicState::Stopped && _sink->blocked()) holds |= MUSIC_HOLD_MIC;
  _cur.holds = holds;
  const bool want = _intent == MusicState::Playing && !holds;
  if (!want) {
    if (_running) { _sink->pause(); _running = false; }
    publish();
    return _intent == MusicState::Stopped ? 100 : 30;
  }

  uint32_t wait = 0;
  if (_pcmFrames == 0 && !decodeNext()) {
    if (_intent != MusicState::Stopped) {            // end of file: play out what is buffered, then move on
      if (_sink->bufferedMs() > 0) {          // (it may have been held just before the end)
        if (!_running && _sink->start(_sinkRate)) _running = true;
        wait = 10;
      }
      else { bool bad = _goodFrames == 0; if (bad) _badInRow++; advance(1, !bad); }
    }
  } else if (_pcmFrames > 0) {
    if (_running && _sinkRate != _rate) {
      if (_sink->bufferedMs() > 0) { publish(); return 10; }
      _sink->pause(); _running = false;
    }
    if (!_running) {
      if (_sink->start(_rate)) { _running = true; _sinkRate = _rate; }
      else if (_sink->blocked()) wait = 30;
      else stopNow(MusicError::NoAudio);
    }
    if (_running) {
      int n = _sink->write(_pcm + 2 * _pcmOff, _pcmFrames);
      if (n < 0) { _running = false; wait = 10; }
      else {
        _pcmOff += n; _pcmFrames -= n; _samples += n;
        if (_pcmFrames > 0) wait = 10;              // output buffer full
      }
    }
  }
  publish();
  return wait;
}

void MusicPlayer::publish() {
  MusicState s = _intent;
  if (s == MusicState::Playing && _cur.holds) s = MusicState::Paused;
  _cur.state = s;
  _cur.durMs = _f ? _meta.durationMs : 0;
  if (_f && _rate) {
    uint64_t done = _samples * 1000 / _rate;
    uint32_t buf = _sink->bufferedMs();
    _cur.posMs = _baseMs + (uint32_t)(done > buf ? done - buf : 0);
    if (_cur.durMs && _cur.posMs > _cur.durMs) _cur.posMs = _cur.durMs;
  } else _cur.posMs = _baseMs;
  _cur.track = _norder ? _pos + 1 : 0; _cur.tracks = _norder;
  OsLock l(_mx);
  MusicStatus next = _cur;
  for (int i = 0; i < _ncmd; i++) {                  // keep optimistic values until their command has run
    if (_cmd[i].op == Op::Volume) next.volume = _st.volume;
    if (_cmd[i].op == Op::Shuffle) next.shuffle = _st.shuffle;
    if (_cmd[i].op == Op::Repeat) next.repeat = _st.repeat;
  }
  _st = next;
}
