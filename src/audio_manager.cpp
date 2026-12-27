#include "os/os_psram.h"
#include "audio_manager.h"
#include "board_config.h"
#include "board_i2c.h"
#include <driver/i2s_std.h>
#include <math.h>

static const uint32_t SAMPLE_RATE = 16000;
static i2s_chan_handle_t s_tx = nullptr;
static i2s_chan_handle_t s_rx = nullptr;        // only while recording
static i2s_std_config_t s_std;                  // shared by TX and RX (full duplex needs identical configs)
static SemaphoreHandle_t s_mx = nullptr;        // guards channel + codec state (audio task / loop / UI)
static bool s_txOn = false;                     // TX enabled = MCLK/BCLK/LRCK running
static bool s_codecHot = false;                 // speaker path needs the clocks
static volatile bool s_listenHold = false;      // wake word / mic test running: no tones into the microphone
static const uint32_t DMA_DESC = 4, DMA_FRAMES = 240;          // 4 x 15 ms per direction (was the default 6)
static const uint32_t DMA_DRAIN_MS = DMA_DESC * DMA_FRAMES * 1000 / SAMPLE_RATE + 4;
static const uint32_t MEDIA_DESC = 6, MEDIA_FRAMES = 480;       // ~65 ms at 44.1 kHz: rides out flash writes and UI load
static AudioManager* s_self = nullptr;           // the instance whose codec music uses
static volatile bool s_media = false;            // music owns the port
static volatile bool s_micWanted = false;        // capture is being set up: music must let go
static uint8_t s_mediaVol = 60;
static volatile bool s_streaming = false;       // audioStream*() (voice note playback): holds the port, no tones

static bool txEnable() {
  if (s_txOn) return true;
  if (!s_tx || i2s_channel_enable(s_tx) != ESP_OK) return false;
  s_txOn = true;
  return true;
}
static void txDisableIfIdle() {
  if (!s_txOn || s_codecHot || s_rx) return;     // the other direction still needs the clocks
  i2s_channel_disable(s_tx);
  s_txOn = false;
}

// (Re)creates the TX channel. A different DMA size needs a new channel; s_std keeps the pins and slot format.
static bool txOpen(uint32_t rate, uint32_t desc, uint32_t frames) {
  if (s_tx) {
    if (s_txOn) { i2s_channel_disable(s_tx); s_txOn = false; }
    i2s_del_channel(s_tx);
    s_tx = nullptr;
  }
  i2s_chan_config_t cfg = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
  cfg.auto_clear = true;
  cfg.dma_desc_num = desc;
  cfg.dma_frame_num = frames;
  if (i2s_new_channel(&cfg, &s_tx, NULL) != ESP_OK) { s_tx = nullptr; return false; }
  i2s_std_config_t std = s_std;
  std.clk_cfg.sample_rate_hz = rate;
  if (i2s_channel_init_std_mode(s_tx, &std) != ESP_OK) { i2s_del_channel(s_tx); s_tx = nullptr; return false; }
  return true;
}

bool audioMediaBlocked() { return s_micWanted || s_rx != nullptr || s_listenHold || s_streaming; }

// s_mx held. Hands the port back in the state the tones and the microphone expect.
void audioMediaStopLocked() {
  if (!s_media) return;
  digitalWrite(PA_CTRL, LOW);
  s_self->codecSuspend();
  s_media = false;
  s_self->_hot = false;
  s_codecHot = false;
  if (!txOpen(SAMPLE_RATE, DMA_DESC, DMA_FRAMES)) Serial.println("[Audio] could not restore the 16 kHz I2S channel");
}

// s_mx held. The microphone takes the port from a playing voice note: its next write fails and the player ends.
void streamStopLocked() {
  if (!s_streaming) return;
  digitalWrite(PA_CTRL, LOW);
  s_streaming = false;
  s_self->_lastPlay = millis();
}

bool audioMediaStart(uint32_t rate) {
  if (!s_self || !s_self->_ok || !s_mx || rate < 8000 || rate > 48000) return false;
  xSemaphoreTake(s_mx, portMAX_DELAY);
  bool ok = false;
  if (!audioMediaBlocked()) {
    digitalWrite(PA_CTRL, LOW);
    s_self->_hot = false;                        // a tone may have left the codec up; configure it afresh
    s_codecHot = false;
    s_media = true;
    // The ES8311 divider row for MCLK = 256 x fs is the same from 16 to 48 kHz, so only the I2S clock changes.
    ok = (txOpen(rate, MEDIA_DESC, MEDIA_FRAMES) || txOpen(rate, DMA_DESC, DMA_FRAMES)) && txEnable();
    if (ok) { delay(5); ok = s_self->codecInit(); }
    if (ok) {
      s_self->_hot = true;
      s_codecHot = true;
      i2cWriteReg(ES8311_I2C_ADDR, 0x32, s_mediaVol ? (uint8_t)(103 + s_mediaVol * 88 / 100) : 0);
      digitalWrite(PA_CTRL, HIGH);
    } else audioMediaStopLocked();
  }
  xSemaphoreGive(s_mx);
  return ok;
}

int audioMediaWrite(const int16_t* stereo, int frames, uint32_t timeoutMs) {
  if (!s_mx) return -1;
  xSemaphoreTake(s_mx, portMAX_DELAY);
  int n = -1;
  if (s_media && !s_micWanted && !s_listenHold && s_tx) {
    size_t written = 0;
    esp_err_t e = i2s_channel_write(s_tx, stereo, (size_t)frames * 4, &written, timeoutMs);
    n = (e == ESP_OK || e == ESP_ERR_TIMEOUT) ? (int)(written / 4) : -1;
  }
  xSemaphoreGive(s_mx);
  return n;
}

void audioMediaStop() {
  if (!s_mx || !s_media) return;
  xSemaphoreTake(s_mx, portMAX_DELAY);
  audioMediaStopLocked();
  xSemaphoreGive(s_mx);
}

void audioMediaVolume(uint8_t percent) {
  s_mediaVol = percent > 100 ? 100 : percent;
  if (!s_mx) return;
  xSemaphoreTake(s_mx, portMAX_DELAY);
  // register 0x32: 0.5 dB per step, 0xBF = 0 dB. No positive gain: full-scale music would clip.
  if (s_media) i2cWriteReg(ES8311_I2C_ADDR, 0x32, s_mediaVol ? (uint8_t)(103 + s_mediaVol * 88 / 100) : 0);
  xSemaphoreGive(s_mx);
}

void audioListenHold(bool on) {
  s_listenHold = on;
  if (on && s_mx) {                              // the tone task holds it while playing; music is stopped here
    xSemaphoreTake(s_mx, portMAX_DELAY);
    audioMediaStopLocked();
    streamStopLocked();
    xSemaphoreGive(s_mx);
  }
}

bool audioStreamBegin() {
  if (!s_self || !s_self->_ok || !s_mx || s_listenHold) return false;
  xSemaphoreTake(s_mx, portMAX_DELAY);
  audioMediaStopLocked();                        // a voice note takes the speaker from music (it resumes afterwards)
  bool ok = s_self->wake();
  if (ok) { s_streaming = true; digitalWrite(PA_CTRL, HIGH); }
  xSemaphoreGive(s_mx);
  return ok;
}

bool audioStreamWrite(const int16_t* mono, int samples) {
  if (!s_streaming) return false;
  int16_t st[128 * 2];
  bool ok = true;
  xSemaphoreTake(s_mx, portMAX_DELAY);
  if (!s_streaming) ok = false;                  // taken away while we waited
  for (int done = 0; ok && done < samples; ) {
    int n = samples - done < 128 ? samples - done : 128;
    for (int i = 0; i < n; i++) st[2 * i] = st[2 * i + 1] = mono[done + i];
    size_t written = 0;
    ok = i2s_channel_write(s_tx, st, n * 4, &written, 200) == ESP_OK;
    done += n;
  }
  s_self->_lastPlay = millis();
  xSemaphoreGive(s_mx);
  return ok;
}

void audioStreamEnd() {
  if (!s_streaming) return;
  xSemaphoreTake(s_mx, portMAX_DELAY);
  delay(DMA_DRAIN_MS);
  digitalWrite(PA_CTRL, LOW);
  s_streaming = false;
  s_self->_lastPlay = millis();
  xSemaphoreGive(s_mx);
}

bool audioCaptureBegin() {
  if (!s_mx) return false;
  s_micWanted = true;                            // music stops asking for the port
  xSemaphoreTake(s_mx, portMAX_DELAY);
  audioMediaStopLocked();                        // amplifier off, back to 16 kHz before the RX channel is added
  streamStopLocked();
  if (!s_tx) { s_micWanted = false; xSemaphoreGive(s_mx); return false; }
  bool ok = (s_rx != nullptr);
  if (!ok) {
    bool wasOn = s_txOn;
    if (s_txOn) { i2s_channel_disable(s_tx); s_txOn = false; }   // add RX with the clocks stopped
    i2s_chan_config_t cfg = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    cfg.dma_desc_num = DMA_DESC;
    cfg.dma_frame_num = DMA_FRAMES;
    ok = i2s_new_channel(&cfg, NULL, &s_rx) == ESP_OK;
    if (ok && (i2s_channel_init_std_mode(s_rx, &s_std) != ESP_OK || !txEnable() || i2s_channel_enable(s_rx) != ESP_OK)) {
      i2s_del_channel(s_rx);
      ok = false;
    }
    if (!ok) { s_rx = nullptr; Serial.println("[Audio] I2S RX channel failed"); }
    if (wasOn) txEnable();
    txDisableIfIdle();
  }
  s_micWanted = false;                           // from here on s_rx says the port is taken
  xSemaphoreGive(s_mx);
  return ok;
}

// Only the capture task calls this, and it has exited before audioCaptureEnd() runs.
int audioCaptureRead(int16_t* stereo, int maxFrames, uint32_t timeoutMs) {
  if (!s_rx || maxFrames <= 0) return -1;
  size_t got = 0;
  esp_err_t e = i2s_channel_read(s_rx, stereo, (size_t)maxFrames * 4, &got, timeoutMs);
  if (e != ESP_OK && e != ESP_ERR_TIMEOUT) return -1;
  return (int)(got / 4);
}

void audioCaptureEnd() {
  if (!s_mx) return;
  xSemaphoreTake(s_mx, portMAX_DELAY);
  if (s_rx) {
    i2s_channel_disable(s_rx);
    i2s_del_channel(s_rx);
    s_rx = nullptr;
    txDisableIfIdle();
  }
  xSemaphoreGive(s_mx);
}

// ── ES8311 register init ──────────────────────────────────────────────────────
// Port of Waveshare's es8311.c (Espressif esp-adf codec driver) for the single
// configuration used here: slave mode, I2S format, 16-bit, MCLK from the MCLK
// pin = 256 x 16 kHz = 4.096 MHz. Divider coefficients are the table row
// {mclk 4096000, rate 16000, pre_div 1, pre_multi 0, adc_div 1, dac_div 1,
//  fs_mode 0, lrck_h 0x00, lrck_l 0xFF, bclk_div 4, adc_osr 0x10, dac_osr 0x10}.
static bool es(uint8_t reg, uint8_t val) { return i2cWriteReg(ES8311_I2C_ADDR, reg, val); }

static uint8_t esRead(uint8_t reg, uint8_t fallback) {
  uint8_t v;
  return i2cReadReg(ES8311_I2C_ADDR, reg, v) ? v : fallback;
}

bool AudioManager::codecInit() {
  if (!i2cProbe(ES8311_I2C_ADDR)) {
    Serial.println("[Audio] ES8311 not found at 0x18");
    return false;
  }
  bool ok = true;
  // Reset, then power-on command
  ok &= es(0x00, 0x1F);
  ok &= es(0x00, 0x00);
  ok &= es(0x00, 0x80);

  // Clock: all clocks on, MCLK from pin, not inverted; SCLK not inverted
  ok &= es(0x01, 0x3F);
  uint8_t r06 = esRead(0x06, 0x03);
  ok &= es(0x06, r06 & ~(1 << 5));

  // Sample-rate dividers (coefficient row above)
  uint8_t r02 = esRead(0x02, 0x00);
  ok &= es(0x02, (r02 & 0x07) | ((1 - 1) << 5) | (0 << 3));   // pre_div-1, pre_multi
  ok &= es(0x03, (0 << 6) | 0x10);                            // fs_mode | adc_osr
  ok &= es(0x04, 0x10);                                       // dac_osr
  ok &= es(0x05, ((1 - 1) << 4) | (1 - 1));                   // adc_div-1 | dac_div-1
  r06 = esRead(0x06, 0x03);
  ok &= es(0x06, (r06 & 0xE0) | (4 - 1));                     // bclk_div-1
  uint8_t r07 = esRead(0x07, 0x00);
  ok &= es(0x07, (r07 & 0xC0) | 0x00);                        // lrck_h
  ok &= es(0x08, 0xFF);                                       // lrck_l

  // Format: slave serial port, I2S, 16-bit in/out
  uint8_t r00 = esRead(0x00, 0x80);
  ok &= es(0x00, r00 & 0xBF);
  ok &= es(0x09, 3 << 2);       // SDP in : 16 bit
  ok &= es(0x0A, 3 << 2);       // SDP out: 16 bit

  // Analog / DAC power-up (same writes as es8311_init)
  ok &= es(0x0D, 0x01);   // power up analog circuitry
  ok &= es(0x0E, 0x02);   // enable analog PGA, ADC modulator
  ok &= es(0x12, 0x00);   // power up DAC
  ok &= es(0x13, 0x10);   // enable output to HP drive
  ok &= es(0x1C, 0x6A);   // ADC EQ bypass, DC offset cancel
  ok &= es(0x37, 0x08);   // bypass DAC equalizer

  // Mic path (as in the vendor example; harmless for playback-only use)
  ok &= es(0x17, 0xC8);
  ok &= es(0x14, 0x1A);

  // DAC volume: 80 % -> (80*256/100)-1
  ok &= es(0x32, (80 * 256 / 100) - 1);
  return ok;
}

// Espressif esp_codec_dev es8311_suspend(): the codec's documented low-power state.
void AudioManager::codecSuspend() {
  es(0x32, 0x00);   // DAC volume to minimum
  es(0x17, 0x00);   // ADC volume
  es(0x0E, 0xFF);   // power down analog PGA / ADC modulator
  es(0x12, 0x02);   // power down DAC
  es(0x14, 0x00);   // mic path off
  es(0x0D, 0xFA);   // power down analog circuitry
  es(0x15, 0x00);
  es(0x02, 0x10);
  es(0x00, 0x00);
  es(0x00, 0x1F);   // reset
  es(0x01, 0x30);
  es(0x01, 0x00);   // all clocks off
  es(0x45, 0x00);
  es(0x0D, 0xFC);
  es(0x02, 0x00);
}

bool AudioManager::wake() {
  if (_hot) return true;
  if (!txEnable()) return false;
  delay(5);                           // let MCLK settle before configuring the codec
  if (!codecInit()) { txDisableIfIdle(); return false; }
  _hot = true;
  s_codecHot = true;
  return true;
}

void AudioManager::sleep() {
  if (!_hot) return;
  digitalWrite(PA_CTRL, LOW);
  codecSuspend();
  _hot = false;
  s_codecHot = false;
  txDisableIfIdle();                  // stops MCLK/BCLK/LRCK and the DMA (kept running while recording)
}

void AudioManager::service() {
  if (s_streaming || s_media || !_hot || (uint32_t)(millis() - _lastPlay) <= 2000) return;
  if (_mx && xSemaphoreTake(_mx, 0) != pdTRUE) return;      // a tone is being written right now
  if (!s_media && _hot && (uint32_t)(millis() - _lastPlay) > 2000) sleep();
  if (_mx) xSemaphoreGive(_mx);
}

bool AudioManager::begin() {
  s_self = this;
  if (_ok) return true;
  boardI2cBegin();

  pinMode(PA_CTRL, OUTPUT);
  digitalWrite(PA_CTRL, LOW);          // amplifier off until a tone plays

  // ── I2S0 master, TX only. MCLK must be running before the codec is configured.
  i2s_chan_config_t chanCfg = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
  chanCfg.auto_clear = true;           // send zeros when the DMA buffers run dry (no buzz)
  chanCfg.dma_desc_num = DMA_DESC;
  chanCfg.dma_frame_num = DMA_FRAMES;
  if (!s_mx) s_mx = xSemaphoreCreateMutex();
  if (!s_mx) return false;
  _mx = s_mx;
  if (i2s_new_channel(&chanCfg, &s_tx, NULL) != ESP_OK) {
    Serial.println("[Audio] i2s_new_channel failed");
    return false;
  }
  i2s_std_config_t stdCfg = {
    .clk_cfg  = I2S_STD_CLK_DEFAULT_CONFIG(SAMPLE_RATE),    // MCLK = 256 x fs by default
    .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
    .gpio_cfg = {
      .mclk = (gpio_num_t)I2S_MCLK,
      .bclk = (gpio_num_t)I2S_BCLK,
      .ws   = (gpio_num_t)I2S_LRCK,
      .dout = (gpio_num_t)I2S_DOUT,
      .din  = (gpio_num_t)I2S_DIN,       // ignored by TX; RX reuses this exact config
      .invert_flags = { .mclk_inv = false, .bclk_inv = false, .ws_inv = false },
    },
  };
  s_std = stdCfg;
  if (i2s_channel_init_std_mode(s_tx, &stdCfg) != ESP_OK) {
    Serial.println("[Audio] I2S init failed");
    i2s_del_channel(s_tx);
    s_tx = nullptr;
    return false;
  }

  // Bring the codec up once to prove it is there, then power it straight back down.
  _ok = true;                          // wake() needs _ok? no — set so play() works afterwards
  if (!wake()) {
    Serial.println("[Audio] ES8311 init failed");
    i2s_del_channel(s_tx);
    s_tx = nullptr;
    _ok = false;
    return false;
  }
  sleep();
  s_self = this;
  Serial.println("[Audio] ES8311 + I2S OK (16 kHz), codec powered down until a tone plays");
  return true;
}

// Writes a sine burst with 2 ms linear fade in/out (avoids clicks), padded with
// a little silence either side so the NS4150B has time to wake / settle.
void AudioManager::playTone(float freqHz, uint32_t ms, float volume) {
  if (!_ok || !s_tx || freqHz <= 0 || ms == 0) return;
  if (volume > 1.0f) volume = 1.0f;

  const uint32_t preFrames  = SAMPLE_RATE * 6 / 1000;    // 6 ms silence (amp wake-up)
  const uint32_t toneFrames = SAMPLE_RATE * ms / 1000;
  const uint32_t postFrames = SAMPLE_RATE * 6 / 1000;
  const uint32_t total = preFrames + toneFrames + postFrames;
  const uint32_t fade = SAMPLE_RATE * 2 / 1000;          // 2 ms
  const float amp = volume * 20000.0f;                   // of 32767 full scale

  if (!wake()) return;
  digitalWrite(PA_CTRL, HIGH);

  OS_PSRAM_BSS static int16_t chunk[256 * 2];                         // 256 stereo frames
  uint32_t done = 0;
  float phase = 0.0f;
  const float step = 2.0f * (float)M_PI * freqHz / (float)SAMPLE_RATE;
  while (done < total) {
    uint32_t n = total - done;
    if (n > 256) n = 256;
    for (uint32_t i = 0; i < n; i++) {
      uint32_t idx = done + i;
      int16_t s = 0;
      if (idx >= preFrames && idx < preFrames + toneFrames) {
        uint32_t t = idx - preFrames;
        float env = 1.0f;
        if (t < fade) env = (float)t / fade;
        else if (toneFrames - t < fade) env = (float)(toneFrames - t) / fade;
        s = (int16_t)(sinf(phase) * amp * env);
        phase += step;
        if (phase > 2.0f * (float)M_PI) phase -= 2.0f * (float)M_PI;
      }
      chunk[2 * i] = s;
      chunk[2 * i + 1] = s;
    }
    size_t written = 0;
    i2s_channel_write(s_tx, chunk, n * 2 * sizeof(int16_t), &written, 200);
    done += n;
  }
  _lastPlay = millis();                                  // service() powers the codec down later
}

void AudioManager::taskEntry(void* self) {
  AudioManager* a = (AudioManager*)self;
  Tone t;
  for (;;) {
    if (xQueueReceive(a->_q, &t, portMAX_DELAY) != pdTRUE) continue;
    xSemaphoreTake(a->_mx, portMAX_DELAY);
    a->playBlocking(t);
    xSemaphoreGive(a->_mx);
  }
}

void AudioManager::play(Tone t) {
  if (!_ok) return;
  if (!_q) {                                     // first use: create the queue + worker (core 0, below the UI)
    _q = xQueueCreate(6, sizeof(Tone));
    if (!_q || !_mx) { _q = nullptr; return; }
    xTaskCreatePinnedToCore(taskEntry, "audio", 4096, this, 2, nullptr, 0);
  }
  // A burst of key ticks must not build a backlog that plays seconds later.
  if (t == Tone::KEY_TICK && uxQueueMessagesWaiting(_q) >= 2) return;
  xQueueSend(_q, &t, 0);                         // never blocks the caller
}

void AudioManager::playBlocking(Tone t) {
  if (s_listenHold || s_streaming || s_media) return;   // mic listening, or speech / music has the speaker
  switch (t) {
    case Tone::KEY_TICK: playTone(1800.0f, 8,  0.25f); break;
    case Tone::UNLOCK:
      playTone(880.0f,  55, 0.35f);
      playTone(1320.0f, 70, 0.35f);
      break;
    case Tone::ERROR: playTone(440.0f, 150, 0.40f); break;
    case Tone::LOCK:  playTone(660.0f, 60,  0.30f); break;
  }
  // i2s_channel_write() returns once the samples are QUEUED, up to the whole DMA ring ahead of the speaker.
  delay(DMA_DRAIN_MS);
  digitalWrite(PA_CTRL, LOW);
  _lastPlay = millis();
}
