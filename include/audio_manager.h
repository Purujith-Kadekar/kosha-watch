#pragma once
// ═══════════════════════════════════════════════════════════════════════════════
//  audio_manager.h — UI sounds via I2S -> ES8311 codec -> NS4150B speaker amp
// ═══════════════════════════════════════════════════════════════════════════════
// Waveshare ESP32-S3-Touch-AMOLED-2.06 audio path:
//   ESP32-S3 I2S0 (MCLK GPIO16, BCLK GPIO41, LRCK GPIO45, DOUT GPIO40)
//     -> ES8311 DAC (I2C 0x18)  -> NS4150B amplifier (enable: GPIO46, HIGH = on)
//
// The same I2S0 port also carries the microphone (ES7210 -> GPIO42): the RX
// channel exists only while a voice note is being recorded (audioCapture*()).
//
// POWER: the codec, its I2S clock and the amplifier are only powered while a
// tone plays (or, for the clock only, while the mic records). A tone wakes the codec; service() (called every loop) powers it
// down again ~2 s after the last sound using Espressif's es8311_suspend()
// register sequence, and stops the I2S clock. Idle audio cost is ~0.
#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <freertos/queue.h>
#include <freertos/semphr.h>

enum class Tone { KEY_TICK, UNLOCK, ERROR, LOCK };

// ---- Microphone path (used by services/mic_es7210.cpp) ----------------------
// Full duplex on I2S0: same pins, rate and slot format as the speaker, so TX and
// RX share MCLK/BCLK/LRCK. audioCaptureBegin() starts the clocks; the amplifier
// stays off. Needs a successful AudioManager::begin() first.
bool audioCaptureBegin();
int  audioCaptureRead(int16_t* stereo, int maxFrames, uint32_t timeoutMs);  // interleaved L/R frames, -1 = error
void audioCaptureEnd();                                                      // deletes the RX channel
void audioListenHold(bool on);   // on: waits for a tone in progress, then drops tones until off

// ---- Streamed speech playback (voice notes; 16 kHz mono) ----------------------
// Tones are dropped while a stream is open. write() blocks for as long as the DMA ring is full.
bool audioStreamBegin();
bool audioStreamWrite(const int16_t* mono, int samples);
void audioStreamEnd();

// ---- Media playback (used by services/music_player_device.cpp) --------------
// The speaker, the microphone and the UI tones share I2S0, which idles at 16 kHz. Ownership:
//   microphone (voice note, wake word, mic test)  >  music  >  UI tones
// audioCaptureBegin() and audioListenHold(true) take the port from music before they return, restore the 16 kHz
// setup, and audioMediaBlocked() stays true until they are finished. While music owns the port, tones are dropped.
bool audioMediaStart(uint32_t rate);                                     // codec + I2S at `rate`, amplifier on
int  audioMediaWrite(const int16_t* stereo, int frames, uint32_t timeoutMs);   // frames written, -1 = not the owner
void audioMediaStop();                                                   // amplifier off, codec down, 16 kHz again
void audioMediaVolume(uint8_t percent);                                  // 0..100 (100 = 0 dB, codec digital volume)
bool audioMediaBlocked();                                                // the microphone owns the port

class AudioManager {
  friend bool audioStreamBegin();
  friend bool audioStreamWrite(const int16_t*, int);
  friend void audioStreamEnd();
  friend void streamStopLocked();
public:
  bool begin();                    // idempotent; leaves the codec powered DOWN
  bool isOK() const { return _ok; }

  // NON-blocking (v6.1): queues the tone for a background task and returns at
  // once. It used to write the samples on the caller's thread, so every beep
  // froze the UI for the whole tone (key tick ~25 ms, unlock ~150 ms, error
  // ~165 ms, plus ~60 ms to wake the codec) — felt as "lag / hang on button press".
  void play(Tone t);

  // Call every loop() iteration: powers the codec down after a period of silence.
  void service();

private:
  friend bool audioMediaStart(uint32_t);
  friend int  audioMediaWrite(const int16_t*, int, uint32_t);
  friend void audioMediaStop();
  friend void audioMediaVolume(uint8_t);
  friend void audioMediaStopLocked();
  bool _ok = false;
  bool _hot = false;               // codec + I2S clock currently running
  uint32_t _lastPlay = 0;
  QueueHandle_t _q = nullptr;
  SemaphoreHandle_t _mx = nullptr;   // guards codec state (task vs service())
  static void taskEntry(void* self);
  void playBlocking(Tone t);

  bool codecInit();                // full power-up / configuration sequence
  void codecSuspend();             // low-power state (Espressif es8311_suspend)
  bool wake();
  void sleep();
  void playTone(float freqHz, uint32_t ms, float volume);
};
