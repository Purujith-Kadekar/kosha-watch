#pragma once
// ═══════════════════════════════════════════════════════════════════════════════
//  amoled_gfx.h — Adafruit_GFX-compatible 320x240 canvas shown on the 410x502 AMOLED
//
//  The whole UI (ui_screens.cpp) is authored in absolute 320x240 landscape
//  pixels and only uses Adafruit_GFX drawing calls. Rather than re-layout ~160 KB
//  of UI code for a different resolution, the UI keeps drawing into this
//  logical 320x240 RGB565 framebuffer (PSRAM), and a low-priority task scales it
//  1.5x (-> 480x360) into the panel's 502x410 landscape view and streams only the
//  dirty region over QSPI.
//
//    logical canvas  320 x 240          (UI draws here, SCREEN_W x SCREEN_H)
//    scaled          480 x 360          (nearest-neighbour, 3 px per 2 logical px)
//    panel landscape 502 x 410          (native 410x502 portrait, rotated 90 deg)
//
//  setRotation(1) / setRotation(3) select the two landscape orientations
//  (180 deg apart) — the IMU auto-rotation in ui_screens.cpp keeps working.
//  Touch coordinates are mapped back through the exact inverse transform
//  (mapTouch), so taps always land on what was drawn.
// ═══════════════════════════════════════════════════════════════════════════════
#include <Arduino.h>
#include <Adafruit_GFX.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>
#include "board_config.h"
#include "co5300_qspi.h"

class AmoledGfx : public Adafruit_GFX {
public:
  AmoledGfx();

  // RGB888 -> RGB565 (the ILI9341 class had this; base Adafruit_GFX does not).
  static constexpr uint16_t color565(uint8_t r, uint8_t g, uint8_t b) {
    return (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
  }

  // Allocates the framebuffer + lookup tables and starts the flush task.
  bool begin(Co5300Qspi* panel);

  // ── Adafruit_GFX drawing core (all draw straight into the framebuffer) ──────
  void drawPixel(int16_t x, int16_t y, uint16_t color) override;
  void writeFillRect(int16_t x, int16_t y, int16_t w, int16_t h, uint16_t color) override;
  void writeFastVLine(int16_t x, int16_t y, int16_t h, uint16_t color) override;
  void writeFastHLine(int16_t x, int16_t y, int16_t w, uint16_t color) override;
  void fillRect(int16_t x, int16_t y, int16_t w, int16_t h, uint16_t color) override;
  void fillScreen(uint16_t color) override;

  // 1 / 3 = the two landscape orientations. 0 / 2 are treated like 1 / 3.
  // NOTE: deliberately does NOT call Adafruit_GFX::setRotation — the logical
  // canvas stays 320x240; only the output transform changes.
  void setRotation(uint8_t r);
  uint8_t rotation() const { return _uiRot; }

  // Maps native panel touch coordinates (0..409, 0..501) to logical canvas
  // coordinates. Returns false when the touch is outside the drawn area.
  bool mapTouch(int nx, int ny, int& lx, int& ly) const;

  // Push everything dirty to the panel right now (blocking).
  void flushNow();
  // Mark the whole canvas dirty (after wake, rotation change, ...).
  void invalidateAll();

  // Display power / brightness (safe to call from any task).
  void panelSleep();
  void panelWake();
  void setBrightness(uint8_t b);

  bool ok() const { return _fb != nullptr && _panel && _panel->ok(); }

private:
  static const int PANEL_W = LCD_WIDTH;      // native portrait 410
  static const int PANEL_H = LCD_HEIGHT;     // native portrait 502
  static const int LAND_W  = PANEL_H;        // landscape view 502
  static const int LAND_H  = PANEL_W;        // landscape view 410
  static const int SCALED_W = (SCREEN_W * 3) / 2;   // 480
  static const int SCALED_H = (SCREEN_H * 3) / 2;   // 360
  static const int OX = (LAND_W - SCALED_W) / 2;    // 11
  static const int OY = (LAND_H - SCALED_H) / 2;    // 25
  static const int STRIP_PX = 8192;

  Co5300Qspi* _panel = nullptr;
  uint16_t* _fb = nullptr;           // SCREEN_W * SCREEN_H, RGB565 native-endian
  uint16_t* _strip = nullptr;        // scaled output staging (internal RAM)
  uint8_t _uiRot = 1;
  bool _cw = true;                   // current landscape direction

  // Lookup tables for the current orientation (rebuilt by setRotation)
  int32_t _rowOffByNx[PANEL_W];      // native x -> logical row offset (ly*SCREEN_W), -1 = outside
  int16_t _colByNy[PANEL_H];         // native y -> logical column lx, -1 = outside

  // Dirty rectangle (logical coords), guarded by _mux
  portMUX_TYPE _mux = portMUX_INITIALIZER_UNLOCKED;
  int16_t _dx0 = SCREEN_W, _dy0 = SCREEN_H, _dx1 = -1, _dy1 = -1;
  inline void markDirty(int x0, int y0, int x1, int y1);

  SemaphoreHandle_t _flushMtx = nullptr;
  TaskHandle_t _task = nullptr;
  volatile bool _paused = false;

  void buildTables();
  void flushDirtyLocked();
  void flushLogicalRect(int lx0, int ly0, int lx1, int ly1);
  static void flushTaskThunk(void* arg);
};
