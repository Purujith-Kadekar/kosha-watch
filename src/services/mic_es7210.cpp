// Microphone adapter (ES7210 ADC on the Waveshare ESP32-S3-Touch-AMOLED-2.06, I2C 0x40, I2S DIN = GPIO42).
//
// A MicSource with a ring buffer (PSRAM) fed by a capture task, so the voice-notes pump never blocks on I2S,
// plus the three-function hardware seam (os_mic_hw_*).
//
// REGISTER SEQUENCE: ported from Espressif's esp_codec_dev ES7210 driver (device/es7210/es7210.c, Apache-2.0),
// the driver Waveshare's factory demo uses for this board. One difference from that demo: it runs all the slots
// in TDM at 24 kHz; here only the two front mics (MIC1, MIC2) are selected, which the driver runs as plain
// stereo I2S. That matches the speaker's 16 kHz / 16-bit Philips format, so RX shares its clocks.
// MIC1 (left slot) is recorded. NOT YET VERIFIED ON HARDWARE.
#include "os/os_port.h"
#if OS_DEVICE
#include "os/voice_notes.h"
#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <freertos/stream_buffer.h>
#include <atomic>
#include "audio_manager.h"
#include "board_config.h"
#include "board_i2c.h"

namespace {
// PGA: 3 dB per step, 8 = 24 dB (the value Waveshare's demo uses)
#define MIC_GAIN_CODE 8
#define MIC_SETTLE_FRAMES (OS_VOICE_RATE / 20)   // first 50 ms after power-up are thrown away
#define MIC_RING_BYTES (OS_VOICE_RATE * 2 * 2)   // 2 s of mono audio; rides out slow SD writes

bool wr(uint8_t reg, uint8_t v) { return i2cWriteReg(ES7210_I2C_ADDR, reg, v); }
bool upd(uint8_t reg, uint8_t mask, uint8_t v) {
  uint8_t r;
  return i2cReadReg(ES7210_I2C_ADDR, reg, r) && wr(reg, (uint8_t)((r & ~mask) | (v & mask)));
}

// es7210_mic_select() for MIC1 + MIC2 (two mics = no TDM).
bool micSelect() {
  bool ok = true;
  for (uint8_t i = 0; i < 4; i++) ok &= upd(0x43 + i, 0x10, 0x00);
  ok &= wr(0x4B, 0xFF); ok &= wr(0x4C, 0xFF);
  for (uint8_t reg = 0x43; reg <= 0x44; reg++) {
    ok &= upd(0x01, 0x0B, 0x00);
    ok &= wr(0x4B, 0x00);
    ok &= upd(reg, 0x10, 0x10);
    ok &= upd(reg, 0x0F, MIC_GAIN_CODE);
  }
  ok &= wr(0x12, 0x00);          // standard I2S on SDOUT1
  return ok;
}

// es7210_stop(): microphones, bias and ADC clocks off.
void codecOff() {
  for (uint8_t reg = 0x47; reg <= 0x4A; reg++) wr(reg, 0xFF);
  wr(0x4B, 0xFF); wr(0x4C, 0xFF);
  wr(0x40, 0xC0); wr(0x01, 0x7F); wr(0x06, 0x07);
}

// es7210_open() (slave) + 16-bit I2S format + es7210_start(). MCLK (256 x fs) must already be running.
bool codecOn() {
  bool ok = true;
  ok &= wr(0x00, 0xFF); ok &= wr(0x00, 0x41);
  ok &= wr(0x01, 0x3F);
  ok &= wr(0x09, 0x30); ok &= wr(0x0A, 0x30);
  ok &= wr(0x23, 0x2A); ok &= wr(0x22, 0x0A); ok &= wr(0x20, 0x0A); ok &= wr(0x21, 0x2A);   // high-pass filters
  ok &= upd(0x08, 0x01, 0x00);                                                             // I2S slave
  ok &= wr(0x40, 0x43); ok &= wr(0x41, 0x70); ok &= wr(0x42, 0x70);                        // analog, mic bias 2.87 V
  ok &= wr(0x07, 0x20); ok &= wr(0x02, 0xC1);                                              // OSR, clock for MCLK = 256 fs
  ok &= micSelect();
  ok &= upd(0x11, 0xE3, 0x60);                                                             // 16 bit, I2S format
  uint8_t clockOff = 0;
  ok &= i2cReadReg(ES7210_I2C_ADDR, 0x01, clockOff);
  // start
  ok &= wr(0x01, clockOff); ok &= wr(0x06, 0x00); ok &= wr(0x40, 0x43);
  for (uint8_t reg = 0x47; reg <= 0x4A; reg++) ok &= wr(reg, 0x08);
  ok &= micSelect();
  ok &= wr(0x40, 0x43); ok &= wr(0x00, 0x71); ok &= wr(0x00, 0x41);
  return ok;
}

std::atomic<bool> s_hwOn{false};       // also the ownership flag: voice notes and the wake word share the mic
int  s_skip = 0;
}  // namespace

extern "C" {
bool os_mic_hw_init(uint32_t sampleRate) {
  if (sampleRate != OS_VOICE_RATE) return false;            // the I2S clocks are fixed at the speaker's rate
  bool idle = false;
  if (!s_hwOn.compare_exchange_strong(idle, true)) return false;   // someone else is recording
  boardI2cBegin();
  if (!i2cProbe(ES7210_I2C_ADDR)) { Serial.println("[Mic] ES7210 not found at 0x40"); s_hwOn = false; return false; }
  if (!audioCaptureBegin()) { s_hwOn = false; return false; }
  delay(5);                                                  // MCLK settles
  if (!codecOn()) { codecOff(); audioCaptureEnd(); s_hwOn = false; Serial.println("[Mic] ES7210 init failed"); return false; }
  s_skip = MIC_SETTLE_FRAMES;
  return true;
}
int os_mic_hw_read(int16_t* out, int maxSamples, uint32_t timeoutMs) {
  int16_t st[256 * 2];
  if (maxSamples > 256) maxSamples = 256;
  int n = audioCaptureRead(st, maxSamples, timeoutMs);
  if (n <= 0) return n;
  int skip = s_skip < n ? s_skip : n;
  s_skip -= skip;
  for (int i = skip; i < n; i++) out[i - skip] = st[2 * i];   // left slot = MIC1
  return n - skip;
}
int os_mic_hw_read_stereo(int16_t* out, int maxFrames, uint32_t timeoutMs) {
  int n = audioCaptureRead(out, maxFrames, timeoutMs);
  if (n <= 0) return n;
  int skip = s_skip < n ? s_skip : n;
  s_skip -= skip;
  if (skip) memmove(out, out + 2 * skip, (size_t)(n - skip) * 4);
  return n - skip;
}
void os_mic_hw_deinit() {
  if (!s_hwOn) return;
  codecOff();                      // while MCLK still runs
  audioCaptureEnd();
  s_hwOn = false;
}
}

namespace {
class Es7210Mic : public MicSource {
public:
  bool start() override {
    if (_on) return true;
    if (_task) return false;                                 // previous capture task has not exited yet
    if (!_sb) {                                              // PSRAM: 64 KB would not fit comfortably in internal RAM
      _store = (uint8_t*)os_alloc_bulk(MIC_RING_BYTES + 1);
      if (_store) _sb = xStreamBufferCreateStatic(MIC_RING_BYTES + 1, 1, _store, &_sbMem);
      if (!_sb) return false;
    }
    if (!os_mic_hw_init(OS_VOICE_RATE)) return false;
    xStreamBufferReset(_sb);
    _dropped = 0;
    _on = true;
    if (xTaskCreatePinnedToCore(&Es7210Mic::run, "os_mic", 4096, this, 5, (TaskHandle_t*)&_task, 1) != pdPASS) {
      _on = false; _task = nullptr; os_mic_hw_deinit(); return false;
    }
    return true;
  }
  int read(int16_t* out, int maxSamples) override {          // also drains what is left after stop()
    if (!_sb) return 0;
    size_t got = xStreamBufferReceive(_sb, out, (size_t)maxSamples * 2, 0);
    return (int)(got / 2);
  }
  void stop() override {
    if (!_on) return;
    _on = false;
    for (int i = 0; i < 50 && _task; i++) delay(10);                          // capture task clears _task when it exits
    os_mic_hw_deinit();
    if (_dropped) os_logf("[mic] %u samples dropped (storage too slow)", (unsigned)_dropped);
  }
private:
  static void run(void* p) {
    Es7210Mic* m = (Es7210Mic*)p;
    int16_t buf[256];
    while (m->_on) {
      int n = os_mic_hw_read(buf, 256, 50);
      if (n > 0) {
        // whole blocks only: a partial send could split a sample and turn the rest of the note into noise
        if (xStreamBufferSpacesAvailable(m->_sb) >= (size_t)n * 2) xStreamBufferSend(m->_sb, buf, (size_t)n * 2, 0);
        else m->_dropped += (uint32_t)n;
      } else vTaskDelay(pdMS_TO_TICKS(5));
    }
    m->_task = nullptr;
    vTaskDelete(nullptr);
  }
  volatile bool _on = false; volatile TaskHandle_t _task = nullptr;
  StreamBufferHandle_t _sb = nullptr; StaticStreamBuffer_t _sbMem; uint8_t* _store = nullptr; uint32_t _dropped = 0;
};
Es7210Mic mic;
}
MicSource* os_mic_source() {
  // Called once at boot. A soft reset during a recording leaves the ES7210 powered, so switch the mics off here.
  boardI2cBegin();
  if (i2cProbe(ES7210_I2C_ADDR)) codecOff();
  return &mic;
}
#endif
