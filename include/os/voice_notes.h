#pragma once
// ═══════════════════════════════════════════════════════════════════════════════
//  voice_notes.h — record (mono 16 kHz) -> MP3 on the media partition -> chunked upload -> VACK. Transcription
//  happens on the board (/asr) and returns as a task in the next snapshot.
//
//  Notes are @mp3/VNOTES/<YYYY-MM-DD_HH-MM-SS>.mp3, encoded while recording (32 kbps CBR) and fsync'ed every
//  2 s, so a power cut leaves a playable file; begin() lists it again. The file STAYS after the board has it.
//  Notes from older firmware (@sd/VNOTES/<id>.pcm, OsVoiceNote::name empty) still upload as PCM until converted.
//  Upload: VSTART enc = 1 (PCM s16le) or 2 (MP3); chunks, CRC and length refer to the file's bytes.
//  Retry policy: VACK ok=0 or no VACK within 10 s of VEND -> retry ONCE. By default the retry uses a NEW id, as the board
//  protocol does (the board must dedupe by CRC+length); OS_CFG_VOICE_RETRY_SAME_ID=1 re-sends the same id.
// ═══════════════════════════════════════════════════════════════════════════════
#include <stdint.h>
#include <stddef.h>
#include "os/ventuno_link.h"
#include "os/os_config.h"
#include "os/mp3_codec.h"
#include "os/voice_player.h"

#ifndef OS_CFG_VOICE_RETRY_SAME_ID
#define OS_CFG_VOICE_RETRY_SAME_ID 0      // the board protocol retries with a NEW id
#endif
#define OS_VOICE_ACK_TIMEOUT_MS 10000
#define OS_VOICE_MAX_NOTES 24
#define OS_VOICE_STALL_MS       10000      // link up but no frame accepted for this long -> attempt failed
#define OS_VOICE_RETRY_LATER_MS 300000     // Failed notes are tried again this often (and on reconnect / reboot)
#define OS_VOICE_MAX_AUTO       3          // ...but the timer gives up after this many failed rounds
#define OS_VOICE_BURST          32         // frames per service() call at most, within OS_VOICE_BURST_MS
#define OS_VOICE_BURST_MS       12
#define OS_VOICE_IO_BYTES       4096       // stdio buffer (PSRAM) for the note file
#define OS_VOICE_SD_RESERVE     (1024 * 1024)   // media partition: recording stops before free space drops below this
#define OS_VOICE_BYTES_PER_SEC  (OS_MP3_KBPS * 1000 / 8)
#define OS_VOICE_SYNC_SAMPLES   (OS_VOICE_RATE * 2)   // fsync interval while recording
#define VL_VOICE_ENC_MP3        2                     // VSTART enc byte (1 = VL_VOICE_ENC_PCM16)
#define OS_VOICE_MAX_LEGACY     64

enum class OsVoiceState : uint8_t { Idle = 0, Recording, Uploading, Failed };
enum class OsNoteStatus : uint8_t { Staged = 0, Uploading, Acked, Refused, Failed };

// Free bytes on the media partition, or -1 if unknown (host; tests override it).
extern "C" long long os_voice_sd_free();

enum class OsVoiceError : uint8_t { None = 0, NoMic, NoStorage, ListFull, WriteFailed, NoSpace, Busy };

struct OsVoiceNote { uint16_t id; uint32_t bytes; uint16_t seconds; OsNoteStatus status; uint8_t fails; int64_t atLocal; char name[32]; };   // name empty: legacy PCM

struct MicSource {                           // ES7210 on the device; synthetic in tests
  virtual ~MicSource() {}
  virtual bool start() = 0;
  virtual int  read(int16_t* out, int maxSamples) = 0;    // non-blocking, returns samples available (0..max)
  virtual void stop() = 0;
};

// Threads: service() runs on the loop task, everything else on the UI task. _mx serialises them.
class VoiceNotes {
public:
  void begin(VentunoLink* link, MicSource* mic);
  bool startRecording();                      // false: see lastError()
  void stopRecording();                       // finalises the file and queues the upload
  void service();                             // recording pump + upload pump (loop task)
  OsVoiceState state() const { return _st; }
  int  level() const { return _level; }       // 0..100 (peak of the last read)
  int  recordSeconds() const { return (int)(_samples / OS_VOICE_RATE); }
  int  noteCount() const;
  int  unsentCount() const;                   // notes not yet ACKed by the board (face badge)
  bool noteAt(int i, OsVoiceNote* out) const; // newest first
  bool deleteNote(uint16_t id);               // removes the file + index entry; emits {"op":"voice.delete"} if it was acked
  bool retryNote(uint16_t id);                // queue a Failed / Refused note again
  OsVoiceError lastError() const { return _err; }   // why the last recording could not start or finish
  uint16_t currentId() const { return _curId; }
  // playback (MP3 notes only). The speaker defaults to the codec; tests inject their own.
  bool play(uint16_t id);
  void stopPlayback();
  uint16_t playingId() const;                 // 0 = nothing
  void setSpeaker(VoiceSpeaker* s) { _spk = s; }
  // one-time conversion of @sd/VNOTES/*.pcm; runs a slice per service() call
  int  legacyCount() const { return _legacyN; }
  bool startConversion();
  bool converting() const { return _cv != Cv::None; }
  int  convertFailures() const { return _cvFail; }
  int  retries() const { return _tries; }
private:
  enum class Up : uint8_t { None, Prep, Start, Chunks, End, WaitAck };
  void loadIndex(); bool saveIndex();
  void insertNote(const OsVoiceNote& v);
  void makeName(char* out, size_t cap, int64_t atLocal, const char* fallback) const;
  void recoverRecording();
  bool encodeFrame(Mp3Encoder* e, int16_t* pcm, void* f);
  void scanLegacy();
  void pumpConversion();
  void endConversionFile(bool ok);
  OsVoiceNote* find(uint16_t id);
  void setState(OsVoiceState s);
  void startUpload(uint16_t id);
  void pumpUpload();
  void finishUpload(OsNoteStatus st);
  void pathFor(char* out, size_t cap, const OsVoiceNote& v) const;
  void legacyPath(char* out, size_t cap, uint16_t id) const;
  void enqueue(uint16_t id, bool front = false);
  void dequeue(uint16_t id);
  void requeueFailed(bool all);
  void abortUpload();                         // back to the queue, to restart from the first frame
  void closeUpload();
  bool writeAudio(const int16_t* s, int n);
  int  oldestAcked() const;
  void storeNextId();
  OsVoiceState idleState() const { return _up != Up::None ? OsVoiceState::Uploading : OsVoiceState::Idle; }
  mutable struct OsMutex* _mx = nullptr;
  OsVoiceError _err = OsVoiceError::None;
  uint32_t _maxBytes = 0;
  char* _io = nullptr; bool _wasConn = false; uint32_t _retryMs = 0, _progressMs = 0, _upStartMs = 0; int _peak = 0;

  VentunoLink* _link = nullptr; MicSource* _mic = nullptr;
  OsVoiceState _st = OsVoiceState::Idle;
  OsVoiceNote _notes[OS_VOICE_MAX_NOTES]; int _n = 0;      // stored newest-first
  uint16_t _nextId = 1, _curId = 0;
  // recording
  char _recPath[96] = ""; uint32_t _bytes = 0; int _level = 0; void* _rf = nullptr;   // FILE*
  char _recName[32] = ""; int64_t _recAt = 0; uint32_t _samples = 0, _maxSamples = 0, _sinceSync = 0;
  Mp3Encoder* _enc = nullptr; int16_t* _frameBuf = nullptr; int _fill = 0; uint64_t _encUs = 0;
  // playback / conversion
  VoiceSpeaker* _spk = nullptr; uint16_t _playId = 0;
  enum class Cv : uint8_t { None, Open, Encode, Verify };
  Cv _cv = Cv::None; uint16_t _legacy[OS_VOICE_MAX_LEGACY]; int _legacyN = 0, _cvI = 0, _cvFail = 0;
  void *_cvIn = nullptr, *_cvOut = nullptr; void* _cvDec = nullptr;
  uint32_t _cvSamples = 0, _cvBytes = 0, _cvCrc = 0, _cvReadCrc = 0, _cvReadBytes = 0, _cvDecoded = 0; int _cvHave = 0;
  char _cvName[32] = "";
  void* _uf = nullptr;                                                                  // FILE* of the file being uploaded
  // upload
  Up _up = Up::None; uint16_t _upId = 0; uint32_t _seq = 0, _total = 0, _sent = 0, _crc = 0, _endMs = 0; int _tries = 0;
  uint8_t _frame[VL_MAX_WRITE]; size_t _frameLen = 0; bool _frameHeld = false;   // frame built but not yet accepted by the radio
  uint16_t _pending[OS_VOICE_MAX_NOTES]; int _np = 0;                           // ids waiting for upload
};
extern VoiceNotes voiceNotes;
