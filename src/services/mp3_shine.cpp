// Unity build of third_party/shine (LGPL v2) so the existing CMake and host Makefiles pick it up.
#include <stddef.h>
void* shine_alloc(size_t n);     // zeroed, PSRAM on the watch (mp3_codec.cpp)
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wregister"
#pragma GCC diagnostic ignored "-Wmisleading-indentation"
#pragma GCC diagnostic ignored "-Wunused-function"
#include "../../third_party/shine/tables.c"
#include "../../third_party/shine/huffman.c"
#include "../../third_party/shine/bitstream.c"
#include "../../third_party/shine/reservoir.c"
#include "../../third_party/shine/l3subband.c"
#include "../../third_party/shine/l3mdct.c"
#include "../../third_party/shine/l3loop.c"
#include "../../third_party/shine/l3bitstream.c"
#include "../../third_party/shine/layer3.c"

#undef e            // l3loop.c defines e = 2.718...
#include "os/mp3_codec.h"
struct Mp3Encoder { shine_t s; };
Mp3Encoder* mp3enc_open(int rate) {
  shine_config_t c;
  memset(&c, 0, sizeof c);
  shine_set_config_mpeg_defaults(&c.mpeg);
  c.wave.channels = PCM_MONO; c.wave.samplerate = rate;
  c.mpeg.mode = MONO; c.mpeg.bitr = OS_MP3_KBPS;
  if (shine_check_config(rate, OS_MP3_KBPS) < 0) return nullptr;
  mp3enc_ram_reset();                   // one encoder is open at a time
  shine_t s = shine_initialise(&c);
  if (!s) return nullptr;
  if (shine_samples_per_pass(s) != OS_MP3_FRAME_SAMPLES) { shine_close(s); return nullptr; }
  Mp3Encoder* e = (Mp3Encoder*)shine_alloc(sizeof(Mp3Encoder));
  if (!e) { shine_close(s); return nullptr; }
  e->s = s;
  return e;
}
const uint8_t* mp3enc_frame(Mp3Encoder* e, int16_t* pcm, int* n) { return shine_encode_buffer_interleaved(e->s, pcm, n); }
void mp3enc_close(Mp3Encoder* e) { if (!e) return; shine_close(e->s); free(e); }
