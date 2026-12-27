#pragma once
// ═══════════════════════════════════════════════════════════════════════════════
//  pmu_manager.h — AXP2101 power-management unit: battery, charger, power-off
//
//  * Configures the charger for a 1S Li-ion/LiPo pack at every boot (4.2 V target,
//    300 mA, 25 mA termination) and raises the discharge cutoff to 3.1 V so the
//    cell is not driven into deep discharge (the PMU default of 2.6 V is too low).
//  * Battery % comes from a filtered open-circuit-voltage curve, cross-checked
//    with the AXP2101's own fuel gauge, and is rate-limited so the display never
//    jumps around (only falls while discharging, only rises while charging).
//  * powerOff() switches ALL PMU rails off (true power-off, ~µA). Deep sleep keeps
//    the AMOLED, audio and sensor rails powered and drains the battery.
// ═══════════════════════════════════════════════════════════════════════════════
#include <Arduino.h>
#include "board_config.h"

class PmuManager {
public:
  bool begin();
  bool isOK() const { return _ok; }

  // 0..100, smoothed and monotonic (see above). Call every few seconds.
  uint8_t getBatteryPercent();

  uint16_t getBatteryMv();     // instantaneous (median of 5), 0 if no battery
  uint8_t  getGaugePercent();  // raw AXP2101 fuel-gauge value (255 = unavailable)
  bool batteryPresent();
  bool isCharging();
  bool vbusPresent();

  // True power-off: the PMU cuts every output rail. Press PWR to start again.
  // Returns only if the PMU did not cut power (caller should fall back).
  bool powerOff();                                   // false = still running (PMU did not cut power)

  // One-line status for the serial log (voltage, gauge, estimate, charger, USB).
  void logStatus();

private:
  bool _ok = false;

  // estimator state
  bool  _haveMv = false;
  float _emaMv = 0;
  bool  _pctValid = false;
  uint8_t _pct = 0;
  bool     _lastPresent = true;      // last confirmed state, returned when an I2C read fails
  bool     _lastUsb = false;
  bool     _lastChg = false;
  uint32_t _lastStepMs = 0;          // last time the shown % was allowed to fall
  uint32_t _lastUpdMs = 0;           // estimator runs at most once per ~4 s
  uint8_t  _outliers = 0;            // consecutive implausible voltage jumps
  uint8_t  _riseCount = 0;           // consecutive 'much higher than shown' updates

  uint8_t percentFromMv(float mv) const;
  uint16_t sampleMv();
};
