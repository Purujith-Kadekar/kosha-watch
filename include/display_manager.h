#pragma once
// ═══════════════════════════════════════════════════════════════════════════════
//  display_manager.h — CO5300 AMOLED (QSPI) + FT3168 touch + UI primitives
// ═══════════════════════════════════════════════════════════════════════════════
// Owns the physical display/touch hardware. Screen-specific drawing (lock,
// vault list, detail, TOTP, ...) lives in ui_screens.*, which calls back
// into DisplayManager::tft() for raw Adafruit_GFX primitives and uses the
// helpers here (drawBtn, the flash-tap feedback system, the wipe transition)
// so every screen looks and behaves consistently.
//
// tft() returns an AmoledGfx: a 320x240 Adafruit_GFX canvas that is scaled
// onto the 410x502 panel by a background flush task (see amoled_gfx.h).
#include <Arduino.h>
#include <Adafruit_GFX.h>
#include "board_config.h"
#include "screen_ctl.h"
#include "amoled_gfx.h"
#include "co5300_qspi.h"
#include "ui_theme.h"       // F16: C_WHITE and other color variables (no longer #defined in board_config.h)

inline bool hitTest(int tx, int ty, int x, int y, int w, int h) {
  return tx >= x && tx < x + w && ty >= y && ty < y + h;
}

class DisplayManager : public IScreenCtl {
public:
  // Brings up the shared I2C bus, the FT3168 touch controller, the CO5300 panel
  // and the framebuffer/flush task. Returns false if the panel or framebuffer
  // could not be initialised (touch failure is logged but not fatal).
  bool begin();

  AmoledGfx& tft() { return _gfx; }

  void setRotation(byte r);
  byte rotation() const { return _rot; }

  // "AIR-GAPPED / System Hardening..." boot animation.
  void showBootSplash();

  // Rounded button with centered label — the one shape every screen reuses.
  void drawBtn(int x, int y, int w, int h, const char* label, uint16_t col,
               int textSize = 1, uint16_t textCol = C_WHITE);

  // Tap feedback: flashes a button white for one frame, then the caller's
  // next loop() tick calls restoreFlashedButton() to redraw it normally.
  // transitionTo() MUST cancel a pending flash before switching screens —
  // otherwise the *previous* screen's button gets painted onto the new one.
  void triggerFlash(int x, int y, int w, int h, uint16_t col, const char* label, int textSize);
  void restoreFlashedButton();
  void cancelFlash() { _flash.active = false; }

  // Fast accent-colored curtain sweep, ~8 full-width band fills.
  void wipeTransition();

  // FT3168 touch read. Returns true while a finger is down and the point is
  // inside the drawn UI area; px/py are logical canvas coordinates
  // (0..SCREEN_W-1, 0..SCREEN_H-1) for the current rotation.
  bool getTouchPoint(int& px, int& py);

  // True if any finger is on the panel (even outside the drawn area).
  bool touchDown() override;
  bool touchOK() const { return _touchOK; }

  // Display power — use around deep sleep.
  void sleepPanel() override;
  void wakePanel() override;
  void setBrightness(uint8_t b) override;

private:
  Co5300Qspi _panel;
  AmoledGfx  _gfx;
  bool _touchOK = false;
  byte _rot = 1;

  struct FlashBtn {
    bool active = false;
    int x = 0, y = 0, w = 0, h = 0;
    uint16_t col = 0;
    const char* label = "";
    int textSize = 1;
  } _flash;

  bool readTouchRaw(int& nx, int& ny, uint8_t& fingers);
  bool touchInit();
  uint16_t lerp565_helper(uint16_t c1, uint16_t c2, float t);  // boot splash halo
};
