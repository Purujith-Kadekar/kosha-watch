// Helix fixed-point MP3 decoder behind MusicDecoder. Decoder: components/helix_mp3 (RealNetworks RPSL 1.0 / RCSL 1.0).
// Built on the device with the OS, and by tools/os_harness/Makefile.music on the host.
#include "os/music_player.h"
#if (OS_DEVICE && defined(OS_ENABLED) && OS_ENABLED) || defined(MUSIC_HOST_HELIX)
#include "mp3dec.h"

namespace {
class HelixDecoder : public MusicDecoder {
public:
  bool open() override { close(); _h = MP3InitDecoder(); return _h != nullptr; }
  void close() override { if (_h) { MP3FreeDecoder(_h); _h = nullptr; } }
  bool decode(const uint8_t* frame, int len, int16_t* pcm, MusicFrameInfo& info) override {
    if (!_h) return false;
    unsigned char* p = const_cast<unsigned char*>(frame);
    int left = len;
    if (MP3Decode(_h, &p, &left, pcm, 0) != ERR_MP3_NONE) return false;
    MP3FrameInfo fi;
    MP3GetLastFrameInfo(_h, &fi);
    if (fi.nChans < 1 || fi.nChans > 2) return false;
    info.rate = fi.samprate; info.channels = fi.nChans; info.samples = fi.outputSamps / fi.nChans;
    return true;
  }
private:
  HMP3Decoder _h = nullptr;
};
}
MusicDecoder* os_music_helix_decoder() { static HelixDecoder d; return &d; }
#endif
