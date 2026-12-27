#pragma once
// Minimal interface PowerManager needs from whatever owns the screen
// (the old DisplayManager or the new LVGL port).
#include <stdint.h>

struct IScreenCtl {
  virtual ~IScreenCtl() {}
  virtual void sleepPanel() = 0;                 // flush last frame, panel off
  virtual void wakePanel() = 0;                  // panel on, repaint
  virtual void setBrightness(uint8_t b) = 0;
  virtual bool touchDown() = 0;                  // a finger is on the glass
};
