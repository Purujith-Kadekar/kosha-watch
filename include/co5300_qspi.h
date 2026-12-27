#pragma once
// ═══════════════════════════════════════════════════════════════════════════════
//  co5300_qspi.h — CO5300 AMOLED panel driver over ESP32-S3 QSPI (SPI2_HOST)
//
//  Compact, self-contained port of the CO5300 init table and QSPI framing used
//  by Waveshare's reference code (Arduino_GFX Arduino_CO5300 + Arduino_ESP32QSPI,
//  BSD-licensed). It only needs ESP-IDF's spi_master driver, so it does NOT pull
//  in esp_lcd (which this project excludes in CMakeLists.txt).
//
//  Panel is used in its native portrait orientation (410 x 502, MADCTL 0x00);
//  rotation/scaling is done by AmoledGfx before pixels get here.
//
//  ── v5.5 60 FPS rework ─────────────────────────────────────────────────────
//  The frame path is now fully asynchronous and copy-free:
//    * LVGL renders RGB565 with LV_COLOR_16_SWAP (big-endian in memory), so the
//      byte order the panel wants on the wire is already in the buffer and DMA
//      streams STRAIGHT out of the LVGL draw buffer. No per-pixel swap, no
//      staging copy (that copy+polling loop was what capped the UI at ~15 fps).
//    * drawAsync() queues an interrupt-driven spi_device_queue_trans() and
//      returns immediately; the LVGL task renders the next strip into the
//      second draw buffer while the DMA engine is still sending this one.
//      waitAsync() blocks on a semaphore given by the transaction-done ISR.
//    * The whole strip is one transaction (ESP32-S3 GDMA has no 4092-byte
//      limit; max_transfer_sz is raised to a full strip), instead of the old
//      1024-pixel chunks, so per-chunk setup overhead is gone too.
//  X and width must be EVEN (CO5300 requirement), as must Y and height.
// ═══════════════════════════════════════════════════════════════════════════════
#include <Arduino.h>
#include <driver/spi_master.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

class Co5300Qspi {
public:
  bool begin();                               // bus + reset + init sequence + clear to black
  bool ok() const { return _ok; }

  // Blocking stream of a w*h RGB565 (native-endian) bitmap to panel position
  // (x,y). Bytes are swapped into a DMA staging buffer, 2048 px per chunk.
  // Also used with px=nullptr + a full window as "fill black". Thread-safe.
  void drawBitmap(uint16_t x, uint16_t y, uint16_t w, uint16_t h, const uint16_t* px);

  // ── async frame path (LVGL flush) ────────────────────────────────────────
  // Starts the window + queues the pixel DMA, returns without waiting.
  // px must be BIG-ENDIAN RGB565 (LV_COLOR_16_SWAP) and stay valid until
  // waitAsync(). Areas larger than the strip limit use the blocking path
  // (with a byte-swap, since LVGL's swap flag is off there — see .cpp).
  void drawAsync(uint16_t x, uint16_t y, uint16_t w, uint16_t h, const uint16_t* px);
  void waitAsync();                           // blocks until the queued transfer finished
  bool asyncBusy();                           // a transfer is (probably) still on the wire
  // Set by the port after the draw buffers exist: the largest single-strip
  // flush the async path will be asked to do (UX_W * strip lines).
  void setStripLimit(uint32_t px) { _stripPx = px; }

  void fillBlack();                           // whole panel -> black (AMOLED pixels off)
  void setBrightness(uint8_t b);              // 0..255
  void displayOn();                           // DISPON + SLPOUT
  void displayOff();                          // DISPOFF + SLPIN (also use before deep sleep)

private:
  static const uint32_t MAX_PX = 410 * 32;    // default strip: 410 x 32 lines (port can lower it)

  spi_device_handle_t _dev = nullptr;
  SemaphoreHandle_t _mtx = nullptr;
  uint16_t* _stage = nullptr;                // DMA staging for the blocking path + fillBlack
  volatile bool _dmaPending = false;         // a queued transfer is on the wire
  uint32_t _stripPx = MAX_PX;                // async-path strip limit (set by the port)
  spi_transaction_t _tData;                  // queued pixel transaction (header or async)
  spi_transaction_ext_t _tExt;               // continuation chunks (no cmd/addr frame)
  bool _ok = false;

  inline void csLow();
  inline void csHigh();
  void cmd(uint8_t c);                        // command, no data
  void cmd8(uint8_t c, uint8_t d);            // command + 1 data byte
  void cmd16x2(uint8_t c, uint16_t a, uint16_t b);  // command + two 16-bit big-endian words
  void setWindowLocked(uint16_t x, uint16_t y, uint16_t w, uint16_t h);
  void streamLocked(uint16_t x, uint16_t y, uint16_t w, uint16_t h,
                    const uint16_t* px, uint32_t count, bool alreadyBigEndian);
  void reapQueuedLocked();                    // block until the queued transfer completed
  void drainAsyncLocked();                    // wait out + CS-high an in-flight async transfer
  void pollStart(spi_transaction_t* t);
  void pollEnd();
};
