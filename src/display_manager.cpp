#include "display_manager.h"
#include "ui_theme.h"
#include "board_i2c.h"
#include <string.h>
#include <math.h>

// ui_theme.h #undefs the C_* macros and declares the runtime color
// variables as extern. All draw calls in this file (drawBtn,
// wipeTransition, showBootSplash) now use the theme-aware variables.

bool DisplayManager::touchInit() {
  // FT3168: pulse reset, put the controller in "monitor" power mode (reg 0xA5 = 0x01,
  // same as Waveshare's driver), and read the chip-ID register for the boot log.
  pinMode(TP_RESET, OUTPUT);
  digitalWrite(TP_RESET, HIGH); delay(1);
  digitalWrite(TP_RESET, LOW);  delay(20);
  digitalWrite(TP_RESET, HIGH); delay(50);
  pinMode(TP_INT, INPUT_PULLUP);

  if (!i2cProbe(FT3168_I2C_ADDR)) {
    Serial.println("[Touch] FT3168 not found on I2C (0x38)");
    return false;
  }
  i2cWriteReg(FT3168_I2C_ADDR, 0xA5, 0x01);
  delay(20);
  uint8_t id = 0;
  if (i2cReadReg(FT3168_I2C_ADDR, 0xA0, id)) {
    Serial.printf("[Touch] FT3168 chip id 0x%02X (0x03 = FT3168)\n", id);
  }
  return true;
}

bool DisplayManager::begin() {
  boardI2cBegin();
  _touchOK = touchInit();

  if (!_panel.begin()) {
    Serial.println("[Display] panel init FAILED");
    return false;
  }
  if (!_gfx.begin(&_panel)) return false;

  // Rotation 1 = boot orientation (see board_config.h UI_ROT1_IS_CW).
  setRotation(1);
  _gfx.fillScreen(0x0000);
  _gfx.flushNow();
  return true;
}

void DisplayManager::setRotation(byte r) {
  _rot = r;
  _gfx.setRotation(r);
}

void DisplayManager::sleepPanel()          { _gfx.panelSleep(); }
void DisplayManager::wakePanel()           { _gfx.panelWake(); }
void DisplayManager::setBrightness(uint8_t b) { _gfx.setBrightness(b); }

// ============================================================================
//  Boot splash (SecureVault) -- vault-door ring sweeps around, a padlock
//  closes and "clicks" shut, SECUREVAULT fades in, segmented bolt-bar fills.
//  Pure black background, emerald green accent.
//  To change the colour theme, edit SPLASH_ACCENT / SPLASH_ACCENT_DIM below.
// ============================================================================
static inline uint16_t splashRgb(uint8_t r, uint8_t g, uint8_t b) {
  return (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}

// Linear blend of two RGB565 colours, t = 0..255
static uint16_t splashMix(uint16_t a, uint16_t b, int t) {
  int ar = (a >> 11) & 0x1F, ag = (a >> 5) & 0x3F, ab = a & 0x1F;
  int br = (b >> 11) & 0x1F, bg = (b >> 5) & 0x3F, bb = b & 0x1F;
  int r = ar + ((br - ar) * t) / 255;
  int g = ag + ((bg - ag) * t) / 255;
  int bl = ab + ((bb - ab) * t) / 255;
  return (uint16_t)((r << 11) | (g << 5) | bl);
}

// One 3 px dot of the vault ring at a given angle (0 deg = top, clockwise)
static void splashRingDot(Adafruit_GFX& t, int cx, int cy, int R, int deg, uint16_t col) {
  float a = (deg - 90) * 0.0174533f;
  t.fillCircle(cx + (int)lroundf(cosf(a) * R), cy + (int)lroundf(sinf(a) * R), 1, col);
}

void DisplayManager::showBootSplash() {
  const uint16_t BG     = 0x0000;
  const uint16_t WHITE  = 0xFFFF;
  const uint16_t GREY   = 0x7BEF;
  const uint16_t DKGREY = 0x2945;
  const uint16_t SPLASH_ACCENT     = splashRgb(0, 230, 118);    // emerald green
  const uint16_t SPLASH_ACCENT_DIM = splashRgb(0, 80, 45);      // ring start / empty cells
  const uint16_t FLASH             = splashRgb(190, 255, 220);  // "click" flash
  const uint16_t SHACKLE           = splashRgb(205, 215, 210);  // steel

  const int cx = SCREEN_W / 2, cy = 84, R = 46;                 // vault ring
  const int FRAMES = 44, FRAME_MS = 50;                         // ~2.2 s total
  const int SWEEP_END = 22;                                     // ring fully drawn
  const int LOCK_START = 6, CLOSE_START = 14, CLOSE_END = 26;   // padlock appears / closes
  const int CLICK = 27;                                         // ring flashes
  const int TXT_START = 26, TXT_END = 38;                       // wordmark fade-in
  const int TXT_Y = 156, TXT_X = cx - (11 * 18) / 2;            // "SECUREVAULT" = 11 * 18 px
  const int SEGS = 12, SEG_W = 14, SEG_GAP = 4, SEG_Y = 212, SEG_H = 5;
  const int SEG_X0 = cx - (SEGS * SEG_W + (SEGS - 1) * SEG_GAP) / 2;

  _gfx.fillScreen(BG);

  // Empty bolt-bar track
  for (int k = 0; k < SEGS; k++)
    _gfx.fillRect(SEG_X0 + k * (SEG_W + SEG_GAP), SEG_Y, SEG_W, SEG_H, DKGREY);

  int drawnDeg = 0, nextTick = 0, litDrawn = 0;

  for (int f = 0; f < FRAMES; f++) {
    // ---- vault ring sweeps clockwise from the top; bolt ticks appear ----
    if (f < SWEEP_END) {
      int curDeg = ((f + 1) * 360) / SWEEP_END;
      for (; drawnDeg < curDeg; drawnDeg += 1)
        splashRingDot(_gfx, cx, cy, R, drawnDeg, splashMix(SPLASH_ACCENT_DIM, SPLASH_ACCENT, (drawnDeg * 255) / 360));
      while (nextTick < 12 && nextTick * 30 <= drawnDeg) {
        float a = (nextTick * 30 - 90) * 0.0174533f;
        _gfx.drawLine(cx + (int)lroundf(cosf(a) * (R + 6)),  cy + (int)lroundf(sinf(a) * (R + 6)),
                      cx + (int)lroundf(cosf(a) * (R + 12)), cy + (int)lroundf(sinf(a) * (R + 12)),
                      SPLASH_ACCENT_DIM);
        nextTick++;
      }
    }

    // ---- padlock: appears open, shackle drops in and locks ----
    if (f >= LOCK_START && f <= CLICK) {
      int L = 12;                                                   // shackle lift in px
      if (f >= CLOSE_END) {
        L = 0;
      } else if (f >= CLOSE_START) {
        int t = ((f - CLOSE_START) * 100) / (CLOSE_END - CLOSE_START);   // 0..100
        L = 12 - (12 * t * t) / 10000;                              // accelerates downward
      }
      _gfx.fillRect(cx - 14, cy - 42, 28, 38, BG);                  // clear shackle area
      _gfx.drawRoundRect(cx - 11, cy - 26 - L, 22, 30, 9, SHACKLE);
      _gfx.drawRoundRect(cx - 10, cy - 25 - L, 20, 28, 8, SHACKLE);
      _gfx.drawRoundRect(cx - 9,  cy - 24 - L, 18, 26, 7, SHACKLE);
      _gfx.fillRoundRect(cx - 17, cy - 4, 34, 28, 4, SPLASH_ACCENT);           // body
      _gfx.fillCircle(cx, cy + 8, 4, BG);                                      // keyhole
      _gfx.fillRect(cx - 2, cy + 8, 4, 9, BG);
    }

    // ---- "click": ring flashes bright for two frames, then settles ----
    if (f == CLICK || f == CLICK + 1 || f == CLICK + 2) {
      uint16_t col = (f == CLICK + 2) ? SPLASH_ACCENT : FLASH;
      for (int d = 0; d < 360; d += 1) splashRingDot(_gfx, cx, cy, R, d, col);
    }

    // ---- wordmark + tagline fade in ----
    if (f >= TXT_START && f <= TXT_END) {
      int t = ((f - TXT_START) * 255) / (TXT_END - TXT_START);
      _gfx.setTextSize(3);
      _gfx.setCursor(TXT_X, TXT_Y);
      _gfx.setTextColor(splashMix(DKGREY, WHITE, t), BG);
      _gfx.print("SECURE");
      _gfx.setTextColor(splashMix(DKGREY, SPLASH_ACCENT, t), BG);
      _gfx.print("VAULT");
      _gfx.setTextSize(1);
      _gfx.setTextColor(splashMix(DKGREY, GREY, t), BG);
      _gfx.setCursor(cx - (19 * 6) / 2, 188);
      _gfx.print("AIR-GAPPED SECURITY");
    }

    // ---- segmented bolt-bar fills across the whole animation ----
    int lit = ((f + 1) * SEGS) / FRAMES;
    for (; litDrawn < lit; litDrawn++)
      _gfx.fillRect(SEG_X0 + litDrawn * (SEG_W + SEG_GAP), SEG_Y, SEG_W, SEG_H,
                    splashMix(SPLASH_ACCENT_DIM, SPLASH_ACCENT, (litDrawn * 255) / (SEGS - 1)));

    delay(FRAME_MS);
  }
  delay(200);
}


// Helper for the boot splash's halo (local to this file)
uint16_t DisplayManager::lerp565_helper(uint16_t c1, uint16_t c2, float t) {
  if (t < 0) t = 0;
  if (t > 1) t = 1;
  uint8_t r1 = (c1 >> 11) & 0x1F;
  uint8_t g1 = (c1 >> 5) & 0x3F;
  uint8_t b1 = c1 & 0x1F;
  uint8_t r2 = (c2 >> 11) & 0x1F;
  uint8_t g2 = (c2 >> 5) & 0x3F;
  uint8_t b2 = c2 & 0x1F;
  uint8_t r = r1 + (uint8_t)((r2 - r1) * t);
  uint8_t g = g1 + (uint8_t)((g2 - g1) * t);
  uint8_t b = b1 + (uint8_t)((b2 - b1) * t);
  return (r << 11) | (g << 5) | b;
}

void DisplayManager::drawBtn(int x, int y, int w, int h, const char* label, uint16_t col,
                              int textSize, uint16_t textCol) {
  _gfx.fillRoundRect(x, y, w, h, 4, col);
  _gfx.drawRoundRect(x, y, w, h, 4, C_ACCENT);
  int lw = strlen(label) * 6 * textSize;
  _gfx.setTextColor(textCol);
  _gfx.setTextSize(textSize);
  _gfx.setCursor(x + (w - lw) / 2, y + (h - 8 * textSize) / 2);
  _gfx.print(label);
}

void DisplayManager::triggerFlash(int x, int y, int w, int h, uint16_t col, const char* label, int textSize) {
  // v10.6 FIX: Use C_ACCENT as the press-flash fill color instead of
  // C_DARKGREY. In the Monochrome theme, C_DARKGREY == C_RED == 0x7BEF
  // (both are mid-gray), so when the OK button (idx 11) was pressed,
  // its flash fill (C_DARKGREY) became the SAME color as the adjacent
  // CLR button (which uses C_RED) — the two buttons visually merged
  // and OK appeared to "disappear" during the press. The user reported
  // this as "OK becomes invisible when pressed".
  //
  // C_ACCENT is the theme's high-contrast outline/highlight color, and
  // is ALWAYS chosen to be visibly distinct from every button color:
  //   - Air-Gapped: cyan (0x07FF) on dark cyan buttons / black bg
  //   - Monochrome: white (0xFFFF) on light/mid/dark gray buttons / black bg
  //   - Emerald:    green (0x07E0) on dark green buttons / black bg
  //   - Sunlight:   dark blue (0x021F) on gray buttons / white bg
  // Using C_ACCENT for the flash guarantees the press is visible in
  // every theme, against every button color, with no color collisions.
  //
  // The label is intentionally NOT drawn during the flash (the brief
  // disappearance of the text is part of the "pressed" feedback).
  _gfx.fillRoundRect(x + 1, y + 1, w - 2, h - 2, 3, C_ACCENT);
  _flash = {true, x, y, w, h, col, label, textSize};
}

void DisplayManager::restoreFlashedButton() {
  if (!_flash.active) return;
  drawBtn(_flash.x, _flash.y, _flash.w, _flash.h, _flash.label, _flash.col, _flash.textSize);
  _flash.active = false;
}

void DisplayManager::wipeTransition() {
  const int bands = 8;
  const int bw = SCREEN_W / bands;
  for (int i = 0; i < bands; i++) {
    _gfx.fillRect(i * bw, 0, bw, SCREEN_H, C_ACCENT);
  }
}

// Reads FT3168 registers 0x02..0x06: [finger count][X hi][X lo][Y hi][Y lo].
// X/Y are 12-bit (low nibble of the hi byte), in the panel's native portrait
// orientation (0..409 x 0..501) — same decoding as Waveshare's Arduino_FT3x68.
bool DisplayManager::readTouchRaw(int& nx, int& ny, uint8_t& fingers) {
  uint8_t b[5];
  if (!i2cReadRegs(FT3168_I2C_ADDR, 0x02, b, sizeof(b))) return false;
  fingers = b[0] & 0x0F;
  nx = ((b[1] & 0x0F) << 8) | b[2];
  ny = ((b[3] & 0x0F) << 8) | b[4];
#if TOUCH_SWAP_XY
  { int t = nx; nx = ny; ny = t; }
#endif
#if TOUCH_INVERT_X
  nx = (LCD_WIDTH - 1) - nx;
#endif
#if TOUCH_INVERT_Y
  ny = (LCD_HEIGHT - 1) - ny;
#endif
  return true;
}

bool DisplayManager::touchDown() {
  if (!_touchOK) return false;
  int nx, ny; uint8_t f;
  return readTouchRaw(nx, ny, f) && f > 0 && f <= 2;
}

bool DisplayManager::getTouchPoint(int& px, int& py) {
  if (!_touchOK) return false;
  int nx, ny; uint8_t f;
  if (!readTouchRaw(nx, ny, f)) return false;
  if (f == 0 || f > 2) return false;              // no finger (or garbage count)
  int lx, ly;
  if (!_gfx.mapTouch(nx, ny, lx, ly)) return false;   // outside the drawn area
  px = constrain(lx, 0, SCREEN_W - 1);
  py = constrain(ly, 0, SCREEN_H - 1);
  return true;
}
