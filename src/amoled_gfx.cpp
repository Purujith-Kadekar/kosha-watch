#include "amoled_gfx.h"
#include <esp_heap_caps.h>
#include <string.h>
#include <esp_memory_utils.h>

AmoledGfx::AmoledGfx() : Adafruit_GFX(SCREEN_W, SCREEN_H) {}

inline void AmoledGfx::markDirty(int x0, int y0, int x1, int y1) {
  portENTER_CRITICAL(&_mux);
  if (x0 < _dx0) _dx0 = x0;
  if (y0 < _dy0) _dy0 = y0;
  if (x1 > _dx1) _dx1 = x1;
  if (y1 > _dy1) _dy1 = y1;
  portEXIT_CRITICAL(&_mux);
}

bool AmoledGfx::begin(Co5300Qspi* panel) {
  _panel = panel;
  const size_t fbBytes = (size_t)SCREEN_W * SCREEN_H * sizeof(uint16_t);
  _fb = (uint16_t*)heap_caps_malloc(fbBytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!_fb) _fb = (uint16_t*)heap_caps_malloc(fbBytes, MALLOC_CAP_8BIT);   // no-PSRAM fallback
  _strip = (uint16_t*)heap_caps_malloc(STRIP_PX * sizeof(uint16_t), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  if (!_strip) _strip = (uint16_t*)heap_caps_malloc(STRIP_PX * sizeof(uint16_t), MALLOC_CAP_8BIT);
  _flushMtx = xSemaphoreCreateMutex();
  if (!_fb || !_strip || !_flushMtx) {
    Serial.println("[Display] framebuffer allocation failed");
    return false;
  }
  memset(_fb, 0, fbBytes);
  setRotation(1);

  // Flush task: low priority, core 0 (the Arduino loop() runs on core 1).
  xTaskCreatePinnedToCore(flushTaskThunk, "gfxflush", 4096, this, 2, &_task, 0);
  Serial.printf("[Display] canvas %dx%d -> panel %dx%d (scaled %dx%d), fb in %s\n",
                SCREEN_W, SCREEN_H, LAND_W, LAND_H, SCALED_W, SCALED_H,
                esp_ptr_external_ram(_fb) ? "PSRAM" : "internal RAM");
  return true;
}

// ── drawing core ──────────────────────────────────────────────────────────────
void AmoledGfx::drawPixel(int16_t x, int16_t y, uint16_t c) {
  if ((uint16_t)x >= SCREEN_W || (uint16_t)y >= SCREEN_H || !_fb) return;
  _fb[(int32_t)y * SCREEN_W + x] = c;
  markDirty(x, y, x, y);
}

void AmoledGfx::writeFillRect(int16_t x, int16_t y, int16_t w, int16_t h, uint16_t c) {
  if (!_fb || w <= 0 || h <= 0) return;
  int x0 = x < 0 ? 0 : x;
  int y0 = y < 0 ? 0 : y;
  int x1 = x + w - 1; if (x1 >= SCREEN_W) x1 = SCREEN_W - 1;
  int y1 = y + h - 1; if (y1 >= SCREEN_H) y1 = SCREEN_H - 1;
  if (x0 > x1 || y0 > y1) return;
  for (int yy = y0; yy <= y1; yy++) {
    uint16_t* row = _fb + (int32_t)yy * SCREEN_W;
    for (int xx = x0; xx <= x1; xx++) row[xx] = c;
  }
  markDirty(x0, y0, x1, y1);
}

void AmoledGfx::writeFastVLine(int16_t x, int16_t y, int16_t h, uint16_t c) { writeFillRect(x, y, 1, h, c); }
void AmoledGfx::writeFastHLine(int16_t x, int16_t y, int16_t w, uint16_t c) { writeFillRect(x, y, w, 1, c); }
void AmoledGfx::fillRect(int16_t x, int16_t y, int16_t w, int16_t h, uint16_t c) { writeFillRect(x, y, w, h, c); }
void AmoledGfx::fillScreen(uint16_t c) { writeFillRect(0, 0, SCREEN_W, SCREEN_H, c); }

// ── orientation ───────────────────────────────────────────────────────────────
void AmoledGfx::setRotation(uint8_t r) {
  uint8_t landscape = (r & 2) ? 3 : 1;         // 0,1 -> 1   2,3 -> 3
  if (_flushMtx) xSemaphoreTake(_flushMtx, portMAX_DELAY);
  _uiRot = landscape;
#if UI_ROT1_IS_CW
  _cw = (landscape == 1);
#else
  _cw = (landscape == 3);
#endif
  buildTables();
  if (_flushMtx) xSemaphoreGive(_flushMtx);
  invalidateAll();
}

// Builds the native-pixel -> logical-pixel lookup for the current orientation.
//   landscape (u,v), u 0..501 left->right, v 0..409 top->bottom
//   CW :  u = 501 - ny,  v = nx          CCW:  u = ny,  v = 409 - nx
//   scaled sx = u - OX, sy = v - OY (must be inside 480x360), logical = s * 2 / 3
void AmoledGfx::buildTables() {
  for (int ny = 0; ny < PANEL_H; ny++) {
    int u = _cw ? (PANEL_H - 1 - ny) : ny;
    int sx = u - OX;
    _colByNy[ny] = (sx >= 0 && sx < SCALED_W) ? (int16_t)((sx * 2) / 3) : (int16_t)-1;
  }
  for (int nx = 0; nx < PANEL_W; nx++) {
    int v = _cw ? nx : (PANEL_W - 1 - nx);
    int sy = v - OY;
    _rowOffByNx[nx] = (sy >= 0 && sy < SCALED_H) ? (int32_t)(((sy * 2) / 3) * SCREEN_W) : -1;
  }
}

bool AmoledGfx::mapTouch(int nx, int ny, int& lx, int& ly) const {
  if (nx < 0) nx = 0;
  if (nx >= PANEL_W) nx = PANEL_W - 1;
  if (ny < 0) ny = 0;
  if (ny >= PANEL_H) ny = PANEL_H - 1;
  int c = _colByNy[ny];
  int32_t r = _rowOffByNx[nx];
  if (c < 0 || r < 0) return false;
  lx = c;
  ly = (int)(r / SCREEN_W);
  return true;
}

// ── flushing ──────────────────────────────────────────────────────────────────
void AmoledGfx::invalidateAll() { markDirty(0, 0, SCREEN_W - 1, SCREEN_H - 1); }

// Streams one logical rectangle (inclusive) to the panel.
void AmoledGfx::flushLogicalRect(int lx0, int ly0, int lx1, int ly1) {
  // logical -> scaled -> landscape
  int sx0 = (lx0 * 3 + 1) / 2,        sx1 = ((lx1 + 1) * 3 + 1) / 2 - 1;
  int sy0 = (ly0 * 3 + 1) / 2,        sy1 = ((ly1 + 1) * 3 + 1) / 2 - 1;
  int u0 = OX + sx0, u1 = OX + sx1;
  int v0 = OY + sy0, v1 = OY + sy1;
  // landscape -> native
  int nx0, nx1, ny0, ny1;
  if (_cw) { nx0 = v0; nx1 = v1; ny0 = PANEL_H - 1 - u1; ny1 = PANEL_H - 1 - u0; }
  else     { nx0 = PANEL_W - 1 - v1; nx1 = PANEL_W - 1 - v0; ny0 = u0; ny1 = u1; }
  if (nx0 < 0) nx0 = 0;
  if (ny0 < 0) ny0 = 0;
  if (nx1 > PANEL_W - 1) nx1 = PANEL_W - 1;
  if (ny1 > PANEL_H - 1) ny1 = PANEL_H - 1;
  // CO5300 needs even start and even size
  nx0 &= ~1; ny0 &= ~1; nx1 |= 1; ny1 |= 1;
  if (nx1 > PANEL_W - 1) nx1 = PANEL_W - 1;
  if (ny1 > PANEL_H - 1) ny1 = PANEL_H - 1;

  const int w = nx1 - nx0 + 1;
  int rowsPerStrip = STRIP_PX / w;
  rowsPerStrip &= ~1;
  if (rowsPerStrip < 2) rowsPerStrip = 2;

  for (int y = ny0; y <= ny1; y += rowsPerStrip) {
    int h = ny1 - y + 1;
    if (h > rowsPerStrip) h = rowsPerStrip;
    uint16_t* out = _strip;
    for (int yy = 0; yy < h; yy++) {
      int c = _colByNy[y + yy];
      if (c < 0) {
        memset(out, 0, (size_t)w * 2);
        out += w;
        continue;
      }
      const uint16_t* col = _fb + c;
      const int32_t* ro = &_rowOffByNx[nx0];
      for (int xx = 0; xx < w; xx++) {
        int32_t r = ro[xx];
        out[xx] = (r < 0) ? 0 : col[r];
      }
      out += w;
    }
    _panel->drawBitmap((uint16_t)nx0, (uint16_t)y, (uint16_t)w, (uint16_t)h, _strip);
  }
}

// Caller holds _flushMtx.
void AmoledGfx::flushDirtyLocked() {
  int x0, y0, x1, y1;
  portENTER_CRITICAL(&_mux);
  x0 = _dx0; y0 = _dy0; x1 = _dx1; y1 = _dy1;
  _dx0 = SCREEN_W; _dy0 = SCREEN_H; _dx1 = -1; _dy1 = -1;
  portEXIT_CRITICAL(&_mux);
  if (x1 < x0 || y1 < y0) return;
  flushLogicalRect(x0, y0, x1, y1);
}

void AmoledGfx::flushNow() {
  if (!ok()) return;
  xSemaphoreTake(_flushMtx, portMAX_DELAY);
  flushDirtyLocked();
  xSemaphoreGive(_flushMtx);
}

void AmoledGfx::flushTaskThunk(void* arg) {
  AmoledGfx* g = (AmoledGfx*)arg;
  for (;;) {
    vTaskDelay(pdMS_TO_TICKS(16));            // ~60 Hz max
    if (g->_paused || !g->ok()) continue;
    xSemaphoreTake(g->_flushMtx, portMAX_DELAY);
    g->flushDirtyLocked();
    xSemaphoreGive(g->_flushMtx);
  }
}

// ── power / brightness ────────────────────────────────────────────────────────
void AmoledGfx::panelSleep() {
  if (!_panel) return;
  flushNow();                // make sure the last frame is on the panel first
  _paused = true;
  xSemaphoreTake(_flushMtx, portMAX_DELAY);   // wait for any in-flight flush to finish
  _panel->displayOff();
  xSemaphoreGive(_flushMtx);
}

void AmoledGfx::panelWake() {
  if (!_panel) return;
  _panel->displayOn();
  invalidateAll();
  _paused = false;
}

void AmoledGfx::setBrightness(uint8_t b) { if (_panel) _panel->setBrightness(b); }
