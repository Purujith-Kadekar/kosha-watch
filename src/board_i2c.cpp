#include "board_i2c.h"
#include "board_config.h"
#include <Wire.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

// All I2C users (LVGL task polls touch; the main loop reads RTC / PMU / IMU) share one
// bus. A Wire transaction is several calls (begin / write / end / request), so without
// a lock two tasks can interleave and corrupt each other's transfers.
static SemaphoreHandle_t s_i2cMtx = nullptr;
struct I2cLock {
  I2cLock() { if (!s_i2cMtx) s_i2cMtx = xSemaphoreCreateRecursiveMutex(); if (s_i2cMtx) xSemaphoreTakeRecursive(s_i2cMtx, portMAX_DELAY); }
  ~I2cLock() { if (s_i2cMtx) xSemaphoreGiveRecursive(s_i2cMtx); }
};

static bool s_i2cUp = false;
static uint32_t s_lastRecoverMs = 0;
static uint32_t s_recoverCount = 0;

// v6.3: the stress test logged "ESP_ERR_INVALID_STATE" from Wire every 13-17 s. That is
// the IDF I2C master driver saying the bus is not in a usable state after an earlier
// transfer timed out / was cut short; it stays that way until the bus is re-initialised.
// Re-initialise it (at most once per second), under the bus lock, then carry on.
static void i2cRecoverLocked() {
  uint32_t now = (uint32_t)millis();
  if (s_recoverCount && (uint32_t)(now - s_lastRecoverMs) < 1000) return;
  s_lastRecoverMs = now; s_recoverCount++;
  Wire.end();
  delay(2);
  if (Wire.begin(I2C_SDA, I2C_SCL)) {
    Wire.setClock(I2C_FREQ_HZ);
    Wire.setTimeOut(50);
  }
}
uint32_t i2cRecoveries() { return s_recoverCount; }

bool boardI2cBegin() {
  if (s_i2cUp) return true;
  s_i2cUp = Wire.begin(I2C_SDA, I2C_SCL);
  if (s_i2cUp) {
    Wire.setClock(I2C_FREQ_HZ);
    Wire.setTimeOut(50);  // ms — keep a stuck bus from stalling the UI loop
  }
  return s_i2cUp;
}

bool i2cProbe(uint8_t addr) {
  I2cLock lk;
  Wire.beginTransmission(addr);
  return Wire.endTransmission() == 0;
}

bool i2cWriteRegs(uint8_t addr, uint8_t reg, const uint8_t* buf, size_t len) {
  I2cLock lk;
  Wire.beginTransmission(addr);
  Wire.write(reg);
  if (len) Wire.write(buf, len);
  bool ok = (Wire.endTransmission() == 0);
  if (!ok) i2cRecoverLocked();
  return ok;
}

bool i2cWriteReg(uint8_t addr, uint8_t reg, uint8_t val) {
  return i2cWriteRegs(addr, reg, &val, 1);
}

bool i2cReadRegs(uint8_t addr, uint8_t reg, uint8_t* buf, size_t len) {
  if (!buf || !len) return false;
  I2cLock lk;
  // Attempt 1: repeated START (standard register read).
  for (int attempt = 0; attempt < 2; attempt++) {
    Wire.beginTransmission(addr);
    Wire.write(reg);
    bool sentOk = (Wire.endTransmission(attempt == 0 ? false : true) == 0);
    if (!sentOk) continue;
    size_t got = Wire.requestFrom((int)addr, (int)len);
    if (got == len) {
      for (size_t i = 0; i < len; i++) buf[i] = (uint8_t)Wire.read();
      return true;
    }
    while (Wire.available()) Wire.read();   // drain a short read before retrying
  }
  i2cRecoverLocked();                       // both attempts failed: reset the bus for the next caller
  return false;
}

bool i2cReadReg(uint8_t addr, uint8_t reg, uint8_t& out) {
  return i2cReadRegs(addr, reg, &out, 1);
}
