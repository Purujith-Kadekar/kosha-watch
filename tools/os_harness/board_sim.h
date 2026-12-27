#pragma once
// Board simulator + fakes shared by the OS harnesses (what the Ventuno board and the radio look like to the watch).
#include "os/ventuno_link.h"
#include "os/voice_notes.h"
#include "os/os_util.h"
#include <vector>
#include <string>
struct FakeRadio : VlTransport {
  bool conn = true; int voiceBusyEvery = 0, calls = 0;
  std::vector<std::vector<uint8_t>> acks, voice; std::string ops;
  bool connected() override { return conn; }
  bool notifyAck(const uint8_t* d, size_t n) override { acks.emplace_back(d, d + n); return true; }
  bool notifyOps(const uint8_t* d, size_t n) override { ops.append((const char*)d, n); return true; }
  bool notifyVoice(const uint8_t* d, size_t n) override { calls++; if (voiceBusyEvery && calls % voiceBusyEvery == 0) return false; voice.emplace_back(d, d + n); return true; }
};
#ifdef VL_F_DATA   // absent only when the harness is built against the pre-protocol baseline
// board -> watch: send a whole stream, chunked like the real board (MTU 247 -> 239 payload bytes per frame).
// `rev` is unused: the protocol carries the revision inside the JSON.
inline void board_push(bool widgets, uint32_t rev, const std::string& js, int service = 6) {
  (void)rev;
  static uint8_t out[20000]; static size_t lens[100];
  size_t nf = vl_build_stream(widgets ? VL_F_WDATA : VL_F_DATA, widgets ? VL_F_WEND : VL_F_END,
                              (const uint8_t*)js.data(), js.size(), VL_MAX_WRITE - VL_DATA_HDR, out, sizeof out, lens, 100);
  size_t off = 0;
  for (size_t i = 0; i < nf; i++) { widgets ? ventunoLink.rxWidgets(out + off, lens[i]) : ventunoLink.rxData(out + off, lens[i]); off += lens[i]; }
  for (int k = 0; k < service; k++) ventunoLink.service();
}
#else
inline void board_push(bool widgets, uint32_t rev, const std::string& js, int service = 6) {
  static uint8_t out[16384]; static size_t lens[200];
  size_t nf = widgets ? vl_build_stream(VL_OP_WDATA_START, VL_OP_WDATA, VL_OP_WEND, rev, (const uint8_t*)js.data(), js.size(), 180, out, sizeof out, lens, 200)
                      : vl_build_stream(VL_OP_SNAP_START, VL_OP_SNAP_CHUNK, VL_OP_SNAP_END, rev, (const uint8_t*)js.data(), js.size(), 180, out, sizeof out, lens, 200);
  size_t off = 0;
  for (size_t i = 0; i < nf; i++) { widgets ? ventunoLink.rxWidgets(out + off, lens[i]) : ventunoLink.rxData(out + off, lens[i]); off += lens[i]; }
  for (int k = 0; k < service; k++) ventunoLink.service();
}
#endif
struct ToneMic : MicSource {
  int left = 0; bool on = false;
  bool start() override { on = true; return true; }
  int read(int16_t* o, int mx) override { int n = left < mx ? left : mx; for (int i = 0; i < n; i++) o[i] = (int16_t)(9000 * ((i / 16) & 1 ? 1 : -1)); left -= n; return n; }
  void stop() override { on = false; }
};
