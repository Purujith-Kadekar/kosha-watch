#include "os/voice_player.h"
#include "os/os_port.h"
#include "minimp3.h"
#include <stdio.h>
#include <string.h>
#include <atomic>
#if OS_DEVICE
#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <freertos/idf_additions.h>
#include "audio_manager.h"
#endif

namespace {
struct Player {
  mp3dec_t dec; uint8_t in[2048]; int16_t pcm[MINIMP3_MAX_SAMPLES_PER_FRAME];
  int have; FILE* f; VoiceSpeaker* out;
};
Player* P = nullptr;
std::atomic<bool> s_busy{false}, s_stop{false};

// Decodes and plays one frame. false: end of file or speaker error.
bool step() {
  Player& p = *P;
  p.have += (int)fread(p.in + p.have, 1, sizeof p.in - p.have, p.f);
  if (p.have <= 0) return false;
  mp3dec_frame_info_t info;
  int n = mp3dec_decode_frame(&p.dec, p.in, p.have, p.pcm, &info);
  if (info.frame_bytes <= 0) return false;                  // only an incomplete frame is left
  p.have -= info.frame_bytes;
  memmove(p.in, p.in + info.frame_bytes, p.have);
  if (n <= 0) return true;
  if (info.channels != 1 || info.hz != 16000) return false;  // not one of our notes
  return p.out->write(p.pcm, n);
}
void finish() {
  fclose(P->f); P->f = nullptr;
  P->out->end();
  s_busy = false;
}
#if OS_DEVICE
TaskHandle_t s_task = nullptr;
void run(void*) {
  for (;;) {
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    if (!s_busy) continue;
    while (!s_stop && step()) {}
    finish();
  }
}
struct Es8311Speaker : VoiceSpeaker {
  bool begin() override { return audioStreamBegin(); }
  bool write(const int16_t* m, int n) override { return audioStreamWrite(m, n); }
  void end() override { audioStreamEnd(); }
};
#endif
}  // namespace

VoiceSpeaker* os_voice_speaker() {
#if OS_DEVICE
  static Es8311Speaker spk; return &spk;
#else
  return nullptr;
#endif
}

bool os_voice_play_start(const char* path, VoiceSpeaker* out) {
  os_voice_play_stop();
  if (!out || s_busy) return false;
  if (!P) P = (Player*)os_alloc_bulk(sizeof(Player));
  if (!P) return false;
#if OS_DEVICE
  // mp3dec_decode_frame() keeps ~16 KB on the stack; this task only reads SD and writes I2S.
  if (!s_task && xTaskCreatePinnedToCoreWithCaps(run, "vn_play", 24 * 1024, nullptr, 3, &s_task, 0, MALLOC_CAP_SPIRAM) != pdPASS) { s_task = nullptr; return false; }
#endif
  FILE* f = fopen(path, "rb");
  if (!f) return false;
  if (!out->begin()) { fclose(f); return false; }
  mp3dec_init(&P->dec); P->have = 0; P->f = f; P->out = out;
  s_stop = false; s_busy = true;
#if OS_DEVICE
  xTaskNotifyGive(s_task);
#endif
  return true;
}
void os_voice_play_stop() {
  if (!s_busy) return;
#if OS_DEVICE
  s_stop = true;
  for (int i = 0; i < 100 && s_busy; i++) delay(10);
#else
  finish();
#endif
}
bool os_voice_play_busy() { return s_busy; }
void os_voice_play_pump() {
#if !OS_DEVICE
  if (s_busy && !step()) finish();
#endif
}
