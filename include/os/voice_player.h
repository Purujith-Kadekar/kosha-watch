#pragma once
// voice_player.h - decodes one MP3 file to a mono 16 kHz speaker. Device: its own task (created on first
// use, PSRAM stack). Host: pumped by VoiceNotes::service().
#include <stdint.h>
struct VoiceSpeaker {
  virtual ~VoiceSpeaker() {}
  virtual bool begin() = 0;
  virtual bool write(const int16_t* mono, int n) = 0;   // blocks while the DMA ring is full
  virtual void end() = 0;
};
VoiceSpeaker* os_voice_speaker();                       // ES8311 on the watch, nullptr on the host
bool os_voice_play_start(const char* fullPath, VoiceSpeaker* out);
void os_voice_play_stop();                              // returns once the file is closed and the speaker released
bool os_voice_play_busy();
void os_voice_play_pump();                              // host only (no-op on the watch)
