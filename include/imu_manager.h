#pragma once
// ═══════════════════════════════════════════════════════════════════════════════
//  imu_manager.h — QMI8658 6-axis IMU (0x6B), auto-rotation and wrist-raise (os_motion)
// ═══════════════════════════════════════════════════════════════════════════════
#include <Arduino.h>

class ImuManager {
public:
  // Returns false if the QMI8658 doesn't answer / has the wrong WHO_AM_I.
  // Shares the I2C bus with touch/RTC/PMU (boardI2cBegin() is idempotent).
  bool begin();
  bool isOK() const { return _ok; }

  void poll(); // refresh the latest accelerometer sample
  bool readAccel(); // same, but says whether rawX/Y/Z are fresh

  // Returns 1 or 3 (landscape orientations, matching tft.setRotation()) if
  // a confident reading is available, or 255 if the device is roughly flat
  // / ambiguous (caller should keep the previous rotation in that case).
  // Which accelerometer axis / sign is used is set by IMU_ROT_AXIS_Y and
  // IMU_ROT_INVERT in board_config.h.
  byte detectRotation() const;

  // Latest raw sample (±2 g full scale -> 16384 counts per g)
  int16_t rawX() const { return _ax; }
  int16_t rawY() const { return _ay; }
  int16_t rawZ() const { return _az; }

private:
  bool _ok = false;
  int16_t _ax = 0, _ay = 0, _az = 0;
};
