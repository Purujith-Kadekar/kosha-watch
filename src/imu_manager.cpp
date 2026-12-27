#include "imu_manager.h"
#include "board_config.h"
#include "board_i2c.h"
#include "error_framework.h"  // F15: formal error logging

// QMI8658 registers (from Waveshare's SensorLib QMI8658Constants.h)
static const uint8_t REG_WHOAMI     = 0x00;   // expect 0x05
static const uint8_t REG_CTRL1      = 0x02;   // bit6 = address auto-increment
static const uint8_t REG_CTRL2      = 0x03;   // accel: [6:4] full-scale, [3:0] ODR
static const uint8_t REG_CTRL7      = 0x08;   // bit0 = accel enable, bit1 = gyro enable
static const uint8_t REG_AX_L       = 0x35;   // AX_L,AX_H,AY_L,AY_H,AZ_L,AZ_H (little endian)
static const uint8_t REG_RESET      = 0x60;   // write 0xB0 to soft-reset
static const uint8_t REG_RST_RESULT = 0x4D;   // reads 0x80 when reset has finished

bool ImuManager::begin() {
  boardI2cBegin();
  _ok = false;

  if (!i2cProbe(QMI8658_I2C_ADDR)) {
    logError(ErrSeverity::ERROR, ErrCode::MPU_INIT_FAILED, ErrSubsystem::ERR_MPU,
             "QMI8658 not found on I2C (0x6B)");
    Serial.println("[IMU] QMI8658 not found at 0x6B");
    return false;
  }

  // Soft reset, wait for the chip to report done (datasheet: <= 15 ms).
  i2cWriteReg(QMI8658_I2C_ADDR, REG_RESET, 0xB0);
  bool resetDone = false;
  for (int i = 0; i < 50; i++) {
    delay(10);
    uint8_t r = 0;
    if (i2cReadReg(QMI8658_I2C_ADDR, REG_RST_RESULT, r) && r == 0x80) { resetDone = true; break; }
  }
  if (!resetDone) {
    logError(ErrSeverity::ERROR, ErrCode::MPU_INIT_FAILED, ErrSubsystem::ERR_MPU,
             "QMI8658 reset did not complete");
    Serial.println("[IMU] reset timeout");
    return false;
  }

  uint8_t id = 0;
  if (!i2cReadReg(QMI8658_I2C_ADDR, REG_WHOAMI, id) || id != 0x05) {
    logError(ErrSeverity::ERROR, ErrCode::MPU_INIT_FAILED, ErrSubsystem::ERR_MPU,
             "QMI8658 WHO_AM_I mismatch");
    Serial.printf("[IMU] WHO_AM_I = 0x%02X (expected 0x05)\n", id);
    return false;
  }

  // Enable register auto-increment so the 6 accel bytes read in one burst.
  uint8_t c1 = 0;
  if (!i2cReadReg(QMI8658_I2C_ADDR, REG_CTRL1, c1) ||          // never write back a register we failed to read
      !i2cWriteReg(QMI8658_I2C_ADDR, REG_CTRL1, c1 | 0x40)) return false;

  // Accel: ±2 g (range code 0), ODR 28 Hz (code 8; raise detection samples at 20 Hz,
  // rotation far slower, so a faster rate only burned current). 16384 counts/g, the same
  // scale as the MPU6050 default this firmware was tuned for, so the 8000-count
  // rotation threshold below still means "about 0.5 g".
  if (!i2cWriteReg(QMI8658_I2C_ADDR, REG_CTRL2, (0 << 4) | 0x08)) return false;

  // Enable the accelerometer (read-modify-write CTRL7, bit0).
  uint8_t c7 = 0;
  if (!i2cReadReg(QMI8658_I2C_ADDR, REG_CTRL7, c7)) return false;
  if (!i2cWriteReg(QMI8658_I2C_ADDR, REG_CTRL7, c7 | 0x01)) return false;
  delay(20);

  _ok = true;
  Serial.println("[IMU] QMI8658 init OK");
  return true;
}

void ImuManager::poll() { readAccel(); }

bool ImuManager::readAccel() {
  if (!_ok) return false;
  uint8_t b[6];
  if (!i2cReadRegs(QMI8658_I2C_ADDR, REG_AX_L, b, sizeof(b))) return false;
  _ax = (int16_t)((b[1] << 8) | b[0]);
  _ay = (int16_t)((b[3] << 8) | b[2]);
  _az = (int16_t)((b[5] << 8) | b[4]);
  return true;
}

byte ImuManager::detectRotation() const {
  if (!_ok) return 255;
  // In landscape the panel's long edge is horizontal, so gravity lies along the
  // panel's native Y axis (long edge) — see IMU_ROT_AXIS_Y in board_config.h.
#if IMU_ROT_AXIS_Y
  int16_t p = _ay, q = _ax;
#else
  int16_t p = _ax, q = _ay;
#endif
  if (abs(p) > abs(q) && abs(p) > 8000) {
    bool pos = (p > 0);
#if IMU_ROT_INVERT
    pos = !pos;
#endif
    return pos ? 1 : 3;
  }
  return 255;
}
