#pragma once
// Pure framing layer (no I/O, no platform): reassembly with full validation + frame builders.
#include <stdint.h>
#include <stddef.h>
#include "os/ventuno_proto.h"

enum class VlReject : uint8_t { None, BadFrame, NoStart, Gap, Duplicate, CountChange, TooLarge, Overflow, LengthMismatch, CrcMismatch, Stalled };
enum class VlResult : uint8_t { Pending, Complete, Rejected };
const char* vl_reject_name(VlReject r);

// Reassembles one stream (snapshot OR widgets). The protocol has no START frame: a transfer begins with the first
// DATA frame and ends with END. Never exposes partial data: data() is valid only after Complete, and only until the
// next frame. A broken transfer reports Rejected exactly ONCE (at its END, or when it stalls), so the board gets one
// ACK ok=0 per transfer rather than one per remaining chunk.
class VlReassembler {
public:
  VlReassembler(uint8_t opData, uint8_t opEnd, size_t maxBytes);
  ~VlReassembler();
  bool    init();                                   // allocates the buffer (PSRAM on device)
  VlResult feed(const uint8_t* f, size_t n, uint32_t nowMs);
  VlResult tick(uint32_t nowMs);                    // Rejected when a transfer stalled
  void    reset();
  bool    inProgress() const { return _state != St::Idle; }
  VlReject lastReject() const { return _reject; }
  const uint8_t* data() const { return _buf; }
  size_t   length() const { return _got; }
  uint32_t rejects() const { return _rejects; }
private:
  enum class St : uint8_t { Idle, Receiving, Poisoned };
  void     poison(VlReject r);
  VlResult fail(VlReject r);
  uint8_t _opD, _opE; size_t _max;
  uint8_t* _buf = nullptr;
  St _state = St::Idle;
  uint32_t _lastMs = 0, _rejects = 0;
  uint16_t _count = 0, _next = 0;
  size_t _got = 0;
  VlReject _reject = VlReject::None;
};

// builders — return frame length, 0 if `cap` too small
size_t vl_build_ack(uint8_t* out, size_t cap, bool ok, uint32_t rev, uint16_t tasks, uint16_t alarms);
size_t vl_build_voice_start(uint8_t* out, size_t cap, uint32_t id, uint32_t rate, uint16_t chunks, uint32_t crc, uint8_t enc = VL_VOICE_ENC_PCM16);
size_t vl_build_voice_chunk(uint8_t* out, size_t cap, uint32_t id, uint16_t seq, const uint8_t* pcm, size_t n);
size_t vl_build_voice_end(uint8_t* out, size_t cap, uint32_t id, uint16_t chunks, uint32_t crc, uint32_t bytes);
bool   vl_parse_vack(const uint8_t* f, size_t n, bool* ok, uint32_t* id);
// LEGACY voice builders: the pre-protocol placeholder layout, which the board does NOT understand. They exist only so
// services/voice_notes.cpp keeps compiling until it moves to the builders above (diff in AGENT_5_REPORT.md).
size_t vl_build_vstart(uint8_t* out, size_t cap, uint16_t id, uint16_t rate, uint32_t totalBytes);
size_t vl_build_vchunk(uint8_t* out, size_t cap, uint16_t id, uint32_t seq, const uint8_t* pcm, size_t n);
size_t vl_build_vend(uint8_t* out, size_t cap, uint16_t id, uint32_t nchunks, uint32_t crc);
// board-side helper (host board simulator in the tests): DATA frames + END, `chunk` payload bytes each.
// Returns the number of frames written back to back into `out`, 0 if they do not fit.
size_t vl_build_stream(uint8_t opData, uint8_t opEnd, const uint8_t* payload, size_t len,
                       size_t chunk, uint8_t* out, size_t outCap, size_t* frameLens, size_t maxFrames);
