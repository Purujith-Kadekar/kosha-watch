#pragma once
// ═══════════════════════════════════════════════════════════════════════════════
//  board_i2c.h — shared on-board I2C bus (GPIO15 SDA / GPIO14 SCL)
//
//  FT3168 touch, AXP2101 PMU, QMI8658 IMU, PCF85063 RTC, ES8311 codec and
//  ES7210 mic ADC all live on this one bus. boardI2cBegin() is idempotent so
//  every driver can call it from its own begin() without caring about order.
// ═══════════════════════════════════════════════════════════════════════════════
#include <Arduino.h>

// Brings up Wire on I2C_SDA/I2C_SCL at I2C_FREQ_HZ exactly once.
bool boardI2cBegin();

// True if a device ACKs its address.
bool i2cProbe(uint8_t addr);

// Register helpers (8-bit register address). Reads try a repeated-START first
// and fall back to STOP + fresh START, which this firmware found necessary on
// some arduino-esp32 core builds. All return false on any bus error.
bool i2cWriteReg(uint8_t addr, uint8_t reg, uint8_t val);
bool i2cWriteRegs(uint8_t addr, uint8_t reg, const uint8_t* buf, size_t len);
bool i2cReadRegs(uint8_t addr, uint8_t reg, uint8_t* buf, size_t len);
bool i2cReadReg(uint8_t addr, uint8_t reg, uint8_t& out);

uint32_t i2cRecoveries();   // number of times the bus was re-initialised after an error (diagnostic)
