#include "co5300_qspi.h"
#include "board_config.h"
#include "board_i2c.h"
#include <soc/gpio_reg.h>
#include <string.h>
#include <esp_heap_caps.h>

// ── CO5300 commands used (see Waveshare / Arduino_CO5300.h) ───────────────────
#define CO5300_SWRESET      0x01
#define CO5300_SLPIN        0x10
#define CO5300_SLPOUT       0x11
#define CO5300_INVOFF       0x20
#define CO5300_DISPOFF      0x28
#define CO5300_DISPON       0x29
#define CO5300_CASET        0x2A
#define CO5300_PASET        0x2B
#define CO5300_RAMWR        0x2C
#define CO5300_MADCTL       0x36
#define CO5300_PIXFMT       0x3A
#define CO5300_BRIGHTNESS   0x51
#define CO5300_CTRLD1       0x53
#define CO5300_CE           0x58
#define CO5300_HBM_BRIGHT   0x63
#define CO5300_SPIMODECTL   0xC4

#define PANEL_HOST          SPI2_HOST     // FSPI; SD card uses HSPI (SPI3), so no clash
#define PANEL_HZ            80000000

// chunk size for the blocking (swap-through-staging) path and fillBlack
static const uint32_t STAGE_PX = 2048;

inline void Co5300Qspi::csLow()  { *(volatile uint32_t*)GPIO_OUT_W1TC_REG = (1UL << LCD_CS); }
inline void Co5300Qspi::csHigh() { *(volatile uint32_t*)GPIO_OUT_W1TS_REG = (1UL << LCD_CS); }

// Polling transactions are only used for the short init/command writes now.
// The pixel path uses queued interrupt transactions (drawAsync/waitAsync).
void Co5300Qspi::pollStart(spi_transaction_t* t) {
  spi_device_polling_start(_dev, t, portMAX_DELAY);
}
void Co5300Qspi::pollEnd() {
  spi_device_polling_end(_dev, portMAX_DELAY);
}

// Command with no payload: QSPI frame = 0x02, 24-bit addr = [0x00, cmd, 0x00]
void Co5300Qspi::cmd(uint8_t c) {
  spi_transaction_ext_t t;
  memset(&t, 0, sizeof(t));
  csLow();
  t.base.flags = SPI_TRANS_MULTILINE_CMD | SPI_TRANS_MULTILINE_ADDR;
  t.base.cmd = 0x02;
  t.base.addr = ((uint32_t)c) << 8;
  t.base.tx_buffer = NULL;
  t.base.length = 0;
  pollStart((spi_transaction_t*)&t); pollEnd();
  csHigh();
}

void Co5300Qspi::cmd8(uint8_t c, uint8_t d) {
  spi_transaction_ext_t t;
  memset(&t, 0, sizeof(t));
  csLow();
  t.base.flags = SPI_TRANS_USE_TXDATA | SPI_TRANS_MULTILINE_CMD | SPI_TRANS_MULTILINE_ADDR;
  t.base.cmd = 0x02;
  t.base.addr = ((uint32_t)c) << 8;
  t.base.tx_data[0] = d;
  t.base.length = 8;
  pollStart((spi_transaction_t*)&t); pollEnd();
  csHigh();
}

void Co5300Qspi::cmd16x2(uint8_t c, uint16_t a, uint16_t b) {
  spi_transaction_ext_t t;
  memset(&t, 0, sizeof(t));
  csLow();
  t.base.flags = SPI_TRANS_USE_TXDATA | SPI_TRANS_MULTILINE_CMD | SPI_TRANS_MULTILINE_ADDR;
  t.base.cmd = 0x02;
  t.base.addr = ((uint32_t)c) << 8;
  t.base.tx_data[0] = a >> 8;
  t.base.tx_data[1] = a & 0xFF;
  t.base.tx_data[2] = b >> 8;
  t.base.tx_data[3] = b & 0xFF;
  t.base.length = 32;
  pollStart((spi_transaction_t*)&t); pollEnd();
  csHigh();
}

// ALDO2 (AXP2101 reg 0x90 bit1). The PMU keeps this across an ESP32 reset, so begin() always switches it on.
static void displayRail(bool on) {
#if PMU_GATE_DISPLAY_RAIL
  boardI2cBegin();
  uint8_t v = 0;
  for (int i = 0; i < 3; i++) {
    if (i2cReadReg(AXP2101_I2C_ADDR, 0x90, v) &&
        i2cWriteReg(AXP2101_I2C_ADDR, 0x90, on ? (uint8_t)(v | 0x02) : (uint8_t)(v & ~0x02))) break;
    delay(5);
  }
  if (on) delay(20);
#else
  (void)on;
#endif
}

bool Co5300Qspi::begin() {
  if (_ok) return true;
  displayRail(true);

  _mtx = xSemaphoreCreateMutex();
  if (!_mtx) return false;

  pinMode(LCD_CS, OUTPUT);
  digitalWrite(LCD_CS, HIGH);

  spi_bus_config_t bus;
  memset(&bus, 0, sizeof(bus));
  bus.mosi_io_num   = LCD_SDIO0;   // QSPI D0
  bus.miso_io_num   = LCD_SDIO1;   // QSPI D1
  bus.sclk_io_num   = LCD_SCLK;
  bus.quadwp_io_num = LCD_SDIO2;   // QSPI D2
  bus.quadhd_io_num = LCD_SDIO3;   // QSPI D3
  bus.data4_io_num = bus.data5_io_num = bus.data6_io_num = bus.data7_io_num = -1;
  // One queued transaction must be able to carry a whole LVGL strip
  // (410 x 32 px, 26240 bytes — ESP32-S3 GDMA chains descriptors, no 4092 B cap).
  bus.max_transfer_sz = (MAX_PX * 2) + 8;
  bus.flags = SPICOMMON_BUSFLAG_MASTER | SPICOMMON_BUSFLAG_GPIO_PINS;
  bus.intr_flags = 0;
  if (spi_bus_initialize(PANEL_HOST, &bus, SPI_DMA_CH_AUTO) != ESP_OK) {
    Serial.println("[Display] spi_bus_initialize failed");
    return false;
  }

  spi_device_interface_config_t dev;
  memset(&dev, 0, sizeof(dev));
  dev.command_bits   = 8;
  dev.address_bits   = 24;
  dev.dummy_bits     = 0;
  dev.mode           = SPI_MODE0;
  dev.clock_source   = SPI_CLK_SRC_DEFAULT;
  dev.clock_speed_hz = PANEL_HZ;
  dev.spics_io_num   = -1;      // CS is driven manually (multi-transaction frames)
  dev.flags          = SPI_DEVICE_HALFDUPLEX;
  dev.queue_size     = 2;       // one in flight + headroom for the blocking path
  if (spi_bus_add_device(PANEL_HOST, &dev, &_dev) != ESP_OK) {
    Serial.println("[Display] spi_bus_add_device failed");
    return false;
  }
  // No spi_device_acquire_bus(): holding the bus keeps an APB power-management lock forever,
  // which blocks light sleep. Each transaction takes the lock for its own duration.

  // staging buffer for the blocking path (byte-swap) and fillBlack
  _stage = (uint16_t*)heap_caps_aligned_alloc(16, STAGE_PX * 2, MALLOC_CAP_DMA);
  if (!_stage) { Serial.println("[Display] staging alloc failed"); return false; }

  // ── Hardware reset (200 ms low, 200 ms settle — per vendor tftInit) ────────
  pinMode(LCD_RESET, OUTPUT);
  digitalWrite(LCD_RESET, HIGH); delay(10);
  digitalWrite(LCD_RESET, LOW);  delay(200);
  digitalWrite(LCD_RESET, HIGH); delay(200);

  // ── Init sequence (co5300_init_operations from Arduino_CO5300.h) ───────────
  cmd(CO5300_SLPOUT);
  delay(120);
  cmd8(0xFE, 0x00);
  cmd8(CO5300_SPIMODECTL, 0x80);
  cmd8(CO5300_PIXFMT, 0x55);               // 16 bit / pixel
  cmd8(CO5300_CTRLD1, 0x20);
  cmd8(CO5300_HBM_BRIGHT, 0xFF);
  cmd(CO5300_DISPON);
  cmd8(CO5300_BRIGHTNESS, 0x00);            // stay dark until GRAM is cleared (no white flash)
  cmd8(CO5300_CE, 0x00);                   // sunlight-enhance off
  delay(10);
  cmd(CO5300_INVOFF);
  cmd8(CO5300_MADCTL, 0x00);               // native orientation, RGB order

  _ok = true;
  fillBlack();                             // clear GRAM so no power-on garbage shows
  setBrightness(PANEL_BRIGHTNESS);
  Serial.printf("[Display] CO5300 %dx%d QSPI up, ASYNC DMA (SCK %d MHz, strip %d px)\n",
                LCD_WIDTH, LCD_HEIGHT, (int)(PANEL_HZ / 1000000), (int)MAX_PX);
  return true;
}

void Co5300Qspi::setWindowLocked(uint16_t x, uint16_t y, uint16_t w, uint16_t h) {
  cmd16x2(CO5300_CASET, x + LCD_COL_OFFSET, x + LCD_COL_OFFSET + w - 1);
  cmd16x2(CO5300_PASET, y, y + h - 1);
  cmd(CO5300_RAMWR);
}

// Reap the queued transaction WITHOUT touching CS (used between chunks of a
// multi-chunk stream while CS stays low across the whole RAMWR burst).
void Co5300Qspi::reapQueuedLocked() {
  spi_transaction_t* done = nullptr;
  spi_device_get_trans_result(_dev, &done, portMAX_DELAY);   // blocks on the ISR-fed queue
}

// Called with _mtx held: wait out any in-flight async transfer, then the bus is idle.
void Co5300Qspi::drainAsyncLocked() {
  if (!_dmaPending) return;
  reapQueuedLocked();
  csHigh();                                 // the async frame ends when CS rises
  _dmaPending = false;
}

// ── async frame path (LVGL flush) ─────────────────────────────────────────────
// `px` must be big-endian RGB565 (LV_COLOR_16_SWAP — always, since the LVGL
// build sets that flag) and stay valid until waitAsync(). CS is held low from
// here until waitAsync() reaps the transfer.
void Co5300Qspi::drawAsync(uint16_t x, uint16_t y, uint16_t w, uint16_t h, const uint16_t* px) {
  if (!_ok || !w || !h) return;
  uint32_t count = (uint32_t)w * h;
  if (count > _stripPx) {
    // Oversized area (only possible if the port degraded to short strips):
    // stream it in chunks through the staging buffer WITHOUT re-swapping —
    // the pixels are already big-endian on this path.
    xSemaphoreTake(_mtx, portMAX_DELAY);
    streamLocked(x, y, w, h, px, count, true);
    xSemaphoreGive(_mtx);
    return;
  }
  xSemaphoreTake(_mtx, portMAX_DELAY);
  setWindowLocked(x, y, w, h);
  csLow();
  memset(&_tData, 0, sizeof(_tData));
  _tData.flags = SPI_TRANS_MODE_QIO;        // 0x32 / 0x003C00 = quad pixel write
  _tData.cmd = 0x32;
  _tData.addr = 0x003C00;
  _tData.tx_buffer = px;                    // DMA reads the LVGL buffer directly
  _tData.length = count << 4;               // bits
  if (spi_device_queue_trans(_dev, &_tData, portMAX_DELAY) == ESP_OK) {
    _dmaPending = true;                     // CS stays low until waitAsync()
  } else {
    csHigh();
  }
  xSemaphoreGive(_mtx);
}

void Co5300Qspi::waitAsync() {
  if (!_dmaPending) return;
  xSemaphoreTake(_mtx, portMAX_DELAY);
  drainAsyncLocked();
  xSemaphoreGive(_mtx);
}

bool Co5300Qspi::asyncBusy() { return _dmaPending; }

// ── blocking chunked stream (shared; caller holds _mtx) ──────────────────────
// Streams count pixels as one CS-low RAMWR burst, STAGE_PX per queued chunk.
// `alreadyBigEndian`: LVGL-flush pixels (LV_COLOR_16_SWAP on) are copied to the
// staging buffer verbatim; native-endian callers (AmoledGfx canvas, boot
// splash) get byte-swapped there. px==nullptr streams zeros (fillBlack).
void Co5300Qspi::streamLocked(uint16_t x, uint16_t y, uint16_t w, uint16_t h,
                              const uint16_t* px, uint32_t count, bool alreadyBigEndian) {
  if (!_ok || !_stage) return;
  drainAsyncLocked();                       // never mix with an in-flight queued transfer
  setWindowLocked(x, y, w, h);

  const uint16_t* src = px;
  csLow();
  for (uint32_t done = 0; done < count; done += STAGE_PX) {
    uint32_t n = count - done > STAGE_PX ? STAGE_PX : count - done;
    if (src) {
      if (alreadyBigEndian) memcpy(_stage, src, n * 2);
      else for (uint32_t i = 0; i < n; i++) {
        uint16_t p = src[i];
        _stage[i] = (uint16_t)((p << 8) | (p >> 8));
      }
      src += n;
    } else {
      memset(_stage, 0, n * 2);             // black filler (fillBlack path)
    }
    bool first = (done == 0);
    if (first) {
      memset(&_tData, 0, sizeof(_tData));
      _tData.flags = SPI_TRANS_MODE_QIO;
      _tData.cmd = 0x32;
      _tData.addr = 0x003C00;
    } else {
      memset(&_tExt, 0, sizeof(_tExt));
      _tExt.base.flags = SPI_TRANS_MODE_QIO | SPI_TRANS_VARIABLE_CMD |
                         SPI_TRANS_VARIABLE_ADDR | SPI_TRANS_VARIABLE_DUMMY;
      // zero command/address/dummy bits: pure data, continues the burst
    }
    spi_transaction_t* t = first ? &_tData : (spi_transaction_t*)&_tExt;
    t->tx_buffer = _stage;
    t->length = n << 4;
    if (spi_device_queue_trans(_dev, t, portMAX_DELAY) != ESP_OK) break;
    reapQueuedLocked();                     // wait for this chunk before reusing _stage
  }
  csHigh();
}

// Blocking path for NATIVE-endian input (Adafruit-GFX canvas, boot splash).
void Co5300Qspi::drawBitmap(uint16_t x, uint16_t y, uint16_t w, uint16_t h, const uint16_t* px) {
  if (!_ok || !w || !h) return;
  xSemaphoreTake(_mtx, portMAX_DELAY);
  streamLocked(x, y, w, h, px, (uint32_t)w * h, false);
  xSemaphoreGive(_mtx);
}

void Co5300Qspi::fillBlack() {
  if (!_ok) return;
  drawBitmap(0, 0, LCD_WIDTH, LCD_HEIGHT, nullptr);
}

void Co5300Qspi::setBrightness(uint8_t b) {
  if (!_ok) return;
  xSemaphoreTake(_mtx, portMAX_DELAY);
  drainAsyncLocked();                       // a polling cmd must not overlap queued DMA
  cmd8(CO5300_BRIGHTNESS, b);
  xSemaphoreGive(_mtx);
}

void Co5300Qspi::displayOn() {
  if (!_ok) return;
  displayRail(true);                        // power first, then wake the panel
  xSemaphoreTake(_mtx, portMAX_DELAY);
  drainAsyncLocked();
  cmd(CO5300_DISPON);  delay(120);
  cmd(CO5300_SLPOUT);  delay(120);
  xSemaphoreGive(_mtx);
}

void Co5300Qspi::displayOff() {
  if (!_ok) return;
  xSemaphoreTake(_mtx, portMAX_DELAY);
  drainAsyncLocked();
  cmd(CO5300_DISPOFF); delay(20);
  cmd(CO5300_SLPIN);   delay(120);          // the datasheet settle time, before its supply changes
  xSemaphoreGive(_mtx);
  displayRail(false);
}
