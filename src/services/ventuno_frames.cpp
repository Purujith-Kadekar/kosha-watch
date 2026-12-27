#include "os/ventuno_frames.h"
#include "os/os_util.h"
#include "os/os_port.h"
#include <string.h>

static inline uint16_t rd16(const uint8_t* p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static inline uint32_t rd32(const uint8_t* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24); }
static inline void wr16(uint8_t* p, uint16_t v) { p[0] = v; p[1] = v >> 8; }
static inline void wr32(uint8_t* p, uint32_t v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }

const char* vl_reject_name(VlReject r) {
  switch (r) {
    case VlReject::None: return "none";           case VlReject::BadFrame: return "bad-frame";
    case VlReject::NoStart: return "no-start";    case VlReject::Gap: return "gap";
    case VlReject::Duplicate: return "duplicate"; case VlReject::CountChange: return "count-change";
    case VlReject::TooLarge: return "too-large";  case VlReject::Overflow: return "overflow";
    case VlReject::LengthMismatch: return "length"; case VlReject::CrcMismatch: return "crc";
    case VlReject::Stalled: return "stalled";
  }
  return "?";
}

VlReassembler::VlReassembler(uint8_t d, uint8_t e, size_t mx) : _opD(d), _opE(e), _max(mx) {}
VlReassembler::~VlReassembler() { os_free_bulk(_buf); }
bool VlReassembler::init() { if (!_buf) _buf = (uint8_t*)os_alloc_bulk(_max); return _buf != nullptr; }
void VlReassembler::reset() { _state = St::Idle; _got = 0; _next = 0; _count = 0; }

// remember the first fault; the rest of this transfer is swallowed until its END
void VlReassembler::poison(VlReject r) { if (_state != St::Poisoned) { _state = St::Poisoned; _reject = r; } _got = 0; }
VlResult VlReassembler::fail(VlReject r) {
  _reject = r; _rejects++; reset();     // partial data is discarded here — the caller can only ever see a complete, verified stream
  return VlResult::Rejected;
}
VlResult VlReassembler::tick(uint32_t now) {
  if (_state != St::Idle && (uint32_t)(now - _lastMs) > VL_STALL_MS)
    return fail(_state == St::Poisoned ? _reject : VlReject::Stalled);
  return VlResult::Pending;
}
VlResult VlReassembler::feed(const uint8_t* f, size_t n, uint32_t now) {
  if (!_buf || n < 1) return fail(VlReject::BadFrame);
  uint8_t op = f[0];
  if (op == _opD) {
    _lastMs = now;
    if (n < VL_DATA_HDR) { poison(VlReject::BadFrame); return VlResult::Pending; }
    uint16_t seq = rd16(f + 1), count = rd16(f + 3);
    if (_state == St::Poisoned) return VlResult::Pending;
    if (_state == St::Idle) {
      _got = 0; _next = 0; _count = count; _state = St::Receiving; _reject = VlReject::None;
    }
    if (count != _count || !count) { poison(VlReject::CountChange); return VlResult::Pending; }
    if (seq < _next) { poison(VlReject::Duplicate); return VlResult::Pending; }
    if (seq > _next || seq >= _count) { poison(VlReject::Gap); return VlResult::Pending; }
    size_t pl = n - VL_DATA_HDR;
    if (_got + pl > _max) { poison(VlReject::TooLarge); return VlResult::Pending; }
    memcpy(_buf + _got, f + VL_DATA_HDR, pl); _got += pl; _next++;
    return VlResult::Pending;
  }
  if (op == _opE) {
    if (_state == St::Poisoned) return fail(_reject);
    if (n != VL_END_LEN) return fail(VlReject::BadFrame);
    if (_state == St::Idle) return fail(VlReject::NoStart);
    if (rd16(f + 1) != _count || rd16(f + 3) != _count) return fail(VlReject::CountChange);
    if (_next != _count) return fail(VlReject::Gap);
    uint32_t crc = rd32(f + 5), len = rd32(f + 9);
    if (_got != len) return fail(VlReject::LengthMismatch);
    if (os_crc32(_buf, _got) != crc) return fail(VlReject::CrcMismatch);
    _state = St::Idle; _reject = VlReject::None;          // data()/length() stay valid until the next DATA frame
    return VlResult::Complete;
  }
  return fail(VlReject::BadFrame);
}

size_t vl_build_ack(uint8_t* o, size_t cap, bool ok, uint32_t rev, uint16_t t, uint16_t a) {
  if (cap < VL_ACK_LEN) return 0;
  o[0] = VL_OP_ACK; o[1] = ok ? 1 : 0; wr32(o + 2, rev); wr16(o + 6, t); wr16(o + 8, a); return VL_ACK_LEN;
}
size_t vl_build_voice_start(uint8_t* o, size_t cap, uint32_t id, uint32_t rate, uint16_t chunks, uint32_t crc) {
  if (cap < 16) return 0;
  o[0] = VL_OP_VSTART; wr32(o + 1, id); wr32(o + 5, rate); o[9] = VL_VOICE_ENC_PCM16; wr16(o + 10, chunks); wr32(o + 12, crc); return 16;
}
size_t vl_build_voice_chunk(uint8_t* o, size_t cap, uint32_t id, uint16_t seq, const uint8_t* pcm, size_t n) {
  if (cap < 7 + n) return 0;
  o[0] = VL_OP_VCHUNK; wr32(o + 1, id); wr16(o + 5, seq); memcpy(o + 7, pcm, n); return 7 + n;
}
size_t vl_build_voice_end(uint8_t* o, size_t cap, uint32_t id, uint16_t chunks, uint32_t crc, uint32_t bytes) {
  if (cap < 15) return 0;
  o[0] = VL_OP_VEND; wr32(o + 1, id); wr16(o + 5, chunks); wr32(o + 7, crc); wr32(o + 11, bytes); return 15;
}
bool vl_parse_vack(const uint8_t* f, size_t n, bool* ok, uint32_t* id) {
  if (n != 6 || f[0] != VL_OP_VACK) return false;
  *ok = f[1] == 1; *id = rd32(f + 2); return true;
}
// ── legacy placeholder layout (see header) ──
size_t vl_build_vstart(uint8_t* o, size_t cap, uint16_t id, uint16_t rate, uint32_t total) {
  if (cap < 9) return 0;
  o[0] = 0x21; wr16(o + 1, id); wr16(o + 3, rate); wr32(o + 5, total); return 9;
}
size_t vl_build_vchunk(uint8_t* o, size_t cap, uint16_t id, uint32_t seq, const uint8_t* pcm, size_t n) {
  if (cap < 7 + n) return 0;
  o[0] = 0x22; wr16(o + 1, id); wr32(o + 3, seq); memcpy(o + 7, pcm, n); return 7 + n;
}
size_t vl_build_vend(uint8_t* o, size_t cap, uint16_t id, uint32_t nchunks, uint32_t crc) {
  if (cap < 11) return 0;
  o[0] = 0x23; wr16(o + 1, id); wr32(o + 3, nchunks); wr32(o + 7, crc); return 11;
}

size_t vl_build_stream(uint8_t opD, uint8_t opE, const uint8_t* payload, size_t len, size_t chunk,
                       uint8_t* out, size_t outCap, size_t* lens, size_t maxFrames) {
  size_t nChunks = len ? (len + chunk - 1) / chunk : 1, nf = 0, off = 0;
  if (nChunks + 1 > maxFrames || nChunks > 0xFFFF) return 0;
  for (size_t i = 0; i < nChunks; i++) {
    size_t pl = (len - i * chunk) < chunk ? (len - i * chunk) : chunk;
    if (off + VL_DATA_HDR + pl > outCap) return 0;
    out[off] = opD; wr16(out + off + 1, (uint16_t)i); wr16(out + off + 3, (uint16_t)nChunks);
    memcpy(out + off + VL_DATA_HDR, payload + i * chunk, pl);
    lens[nf++] = VL_DATA_HDR + pl; off += VL_DATA_HDR + pl;
  }
  if (off + VL_END_LEN > outCap) return 0;
  out[off] = opE; wr16(out + off + 1, (uint16_t)nChunks); wr16(out + off + 3, (uint16_t)nChunks);
  wr32(out + off + 5, os_crc32(payload, len)); wr32(out + off + 9, (uint32_t)len);
  lens[nf++] = VL_END_LEN;
  return nf;
}
