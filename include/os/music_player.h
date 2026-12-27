#pragma once
// ═══════════════════════════════════════════════════════════════════════════════
//  music_player.h -- MP3 playback service. Portable core (no Arduino, no LVGL); the device sink, task and
//  power lock are in services/music_player_device.cpp.
//
//  Threading: every public method is safe from any task. Commands are only queued; all file I/O and decoding happen
//  in pump(), which one task (the player task, or a test) calls. Readers get copies taken under the lock.
//
//  The player only opens files below its media root (OS_MEDIA_ROOT). It never touches the vault partition.
// ═══════════════════════════════════════════════════════════════════════════════
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include "os/os_port.h"

#if __has_include("os/os_media.h")
#include "os/os_media.h"
#else                                  // Agent 4's interface; a "not mounted" stub until their code is merged
#define OS_MEDIA_ROOT "/mp3"
bool os_media_mounted();
#define MUSIC_MEDIA_STUB 1
#endif

#define MUSIC_PAGE_SIZE     20
#define MUSIC_MAX_ENTRIES   2000         // per folder
#define MUSIC_NAME_POOL     (96 * 1024)  // bytes of names per folder (PSRAM)
#define MUSIC_PATH_MAX      384
#define MUSIC_NAME_MAX      256
#define MUSIC_PCM_FRAMES    1152         // largest MP3 frame, per channel
#define MUSIC_IN_BYTES      4096

enum class MusicState : uint8_t { Stopped, Playing, Paused };
enum class MusicRepeat : uint8_t { Off = 0, All, One };
enum class MusicError : uint8_t { None, NoCard, BadFile, NoAudio };
enum : uint8_t { MUSIC_HOLD_MIC = 1, MUSIC_HOLD_ALERT = 2 };   // playback is held while any bit is set

struct MusicSink {                       // PCM output (stereo s16)
  virtual ~MusicSink() {}
  virtual bool start(int rate) = 0;      // take the speaker; false = in use (microphone) or broken
  virtual int  write(const int16_t* stereo, int frames) = 0;   // frames accepted (0 = full), -1 = output taken away
  virtual void pause() = 0;              // amp off, speaker released, buffered audio kept
  virtual void flush() = 0;              // drop buffered audio
  virtual uint32_t bufferedMs() = 0;     // accepted but not yet heard
  virtual bool blocked() = 0;            // the microphone owns the audio port
  virtual void setVolume(int pct) = 0;
};

struct MusicFrameInfo { int rate = 0, channels = 0, samples = 0; };   // samples = per channel
struct MusicDecoder {
  virtual ~MusicDecoder() {}
  virtual bool open() = 0;               // allocate; also resets
  virtual void close() = 0;
  // Decode the one frame at `frame` (header already validated, `len` bytes). false = no audio from this frame.
  virtual bool decode(const uint8_t* frame, int len, int16_t* pcm, MusicFrameInfo& info) = 0;
};

// ---- MP3 container helpers (services/music_mp3.cpp) --------------------------
struct Mp3Header { int rate, channels, samples, bytes, kbps, version; };   // version: 1 = MPEG1, 2 = MPEG2, 25 = 2.5
bool mp3_parse_header(const uint8_t* p4, Mp3Header& h);          // Layer III only, no free-format
struct Mp3Meta {
  char title[128] = "", artist[96] = "";                          // UTF-8, empty = no tag
  uint32_t audioStart = 0, audioBytes = 0, durationMs = 0;
  bool hasToc = false; uint8_t toc[100] = {0};
};
bool mp3_read_meta(FILE* f, uint32_t fileSize, Mp3Meta& m);       // false = no MP3 frame found
void mp3_title_from_name(const char* fileName, char* out, size_t cap);
bool mp3_is_mp3_name(const char* fileName);

// ---- folder listing ----------------------------------------------------------
struct MusicEntry { char name[MUSIC_NAME_MAX]; bool isDir; };

struct MusicStatus {
  MusicState state = MusicState::Stopped;
  uint8_t    holds = 0;                 // MUSIC_HOLD_*: state reads Paused while held
  MusicError error = MusicError::None;
  MusicRepeat repeat = MusicRepeat::Off;
  bool  shuffle = false, hasTrack = false;
  int   volume = 60, track = 0, tracks = 0;                       // track is 1-based
  uint32_t posMs = 0, durMs = 0, serial = 0;                      // serial: bumps on every new track
  char  title[128] = "", artist[96] = "";
};

class MusicPlayer {
public:
  void begin(MusicSink* sink, MusicDecoder* dec, const char* root = OS_MEDIA_ROOT, bool (*mounted)() = nullptr);
  bool ready() const { return _sink != nullptr; }
  void setKick(void (*kick)()) { _kick = kick; }                  // device: (re)start the player task

  // ---- commands ----
  void browse(const char* relDir);                                // "" = root
  void playEntry(int entryIndex, uint32_t listGen);               // a file of the browsed folder; the folder becomes the queue
  void toggle();
  void play();
  void pause();
  void next();
  void prev();
  void stop();
  void seekPermille(int pm);                                      // 0..1000 of the duration
  void setVolume(int pct);                                        // 0..100
  void setShuffle(bool on);
  void setRepeat(MusicRepeat r);
  void setHold(uint8_t bit, bool on);                             // cheap; call as often as you like
  void savePrefs();                                               // volume / shuffle / repeat -> flash

  // ---- readers ----
  MusicStatus status() const;
  bool cardPresent() const;
  uint32_t listGen() const;                                       // changes when a browse result (or failure) arrives
  bool listBusy() const;
  bool listTruncated() const;
  int  entryCount() const;
  bool entryAt(int i, MusicEntry& out) const;
  void listDir(char* out, size_t cap) const;                      // folder of the current listing, relative to the root

  // ---- service ----
  uint32_t pump();                      // one step; returns how long to wait before the next call (ms)
  bool idle() const;                    // stopped and nothing queued: the task may end

private:
  struct Listing {
    char dir[MUSIC_PATH_MAX] = "";
    char* pool = nullptr; uint32_t* off = nullptr; uint8_t* isDir = nullptr;
    int count = 0; uint32_t used = 0; bool truncated = false;
    bool alloc();
    void clear() { count = 0; used = 0; truncated = false; dir[0] = 0; }
    const char* name(int i) const { return pool + off[i]; }
  };
  enum class Op : uint8_t { Browse, Play, Toggle, Resume, Pause, Next, Prev, Stop, Seek, Volume, Shuffle, Repeat };
  struct Cmd { Op op; int32_t arg; uint32_t gen; };
  static const int NCMD = 16;

  void post(Op op, int32_t arg = 0, uint32_t gen = 0);
  void apply(const Cmd& c);
  void doBrowse(const char* relDir);
  void startQueue(int entryIndex);
  bool openTrack(int orderPos);                    // _order[orderPos]
  void closeTrack();
  void stopNow(MusicError why);
  void advance(int dir, bool natural);
  void buildOrder(int firstFile);
  void seekTo(int permille);
  bool decodeNext();                               // fills _pcm; false = end of file or error
  void publish();

  mutable OsMutex* _mx = os_mutex_new();
  MusicSink* _sink = nullptr; MusicDecoder* _dec = nullptr;
  void (*_kick)() = nullptr; bool (*_mounted)() = nullptr;
  char _root[64] = OS_MEDIA_ROOT;

  Cmd _cmd[NCMD]; int _ncmd = 0;
  char _wantDir[MUSIC_PATH_MAX] = "";
  volatile uint8_t _holdReq = 0;

  Listing _list, _queue;                           // browsed folder / folder being played
  uint32_t _listGen = 0; bool _listBusy = false;
  uint16_t* _order = nullptr; int _norder = 0, _pos = -1;          // play order (entry indices into _queue)

  FILE* _f = nullptr; Mp3Meta _meta;
  uint8_t* _in = nullptr; int _inLen = 0, _inPos = 0; bool _eof = false;
  int16_t* _pcm = nullptr; int _pcmFrames = 0, _pcmOff = 0, _rate = 0;
  uint32_t _baseMs = 0, _rng = 1; uint64_t _samples = 0;           // position = base + samples/rate - buffered
  int _sinkRate = 0; bool _running = false;                        // sink started and not paused
  int _badInRow = 0; int _goodFrames = 0; uint32_t _junk = 0;

  MusicState _intent = MusicState::Stopped;
  MusicStatus _st;                                 // published copy
  MusicStatus _cur;                                // player-task copy
  bool _prefsDirty = false;
};

extern MusicPlayer musicPlayer;
void os_music_device_init();             // device only: sink, decoder, task hook (services/music_player_device.cpp)
