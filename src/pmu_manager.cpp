#include "pmu_manager.h"
#include "board_i2c.h"
#include <math.h>

// AXP2101 registers (verified against Waveshare's XPowersLib)
static const uint8_t REG_STATUS1      = 0x00;   // bit3: battery present, bit5: VBUS good
static const uint8_t REG_STATUS2      = 0x01;   // [7:5] 001 charging, 010 discharging, 000 standby
static const uint8_t REG_VINDPM       = 0x15;   // [3:0]: 3.88 V + 80 mV steps
static const uint8_t REG_IIN_LIM      = 0x16;   // [2:0]: 100/500/900/1000/1500/2000 mA
static const uint8_t REG_TS_H         = 0x36;   // TS pin ADC, [5:0] high, 0x37 low
static const uint8_t REG_TS_CTRL      = 0x50;
static const uint8_t REG_IC_TYPE      = 0x03;
static const uint8_t REG_COMMON_CFG   = 0x10;   // bit0: soft power-off
static const uint8_t REG_GAUGE_CTRL   = 0x18;   // bit3: fuel gauge enable
static const uint8_t REG_VOFF_SET     = 0x24;   // [2:0]: (mV - 2600) / 100
static const uint8_t REG_ADC_CTRL     = 0x30;   // bit0 VBAT, bit2 VBUS, bit3 VSYS
static const uint8_t REG_VBAT_H       = 0x34;   // [4:0] = mV[12:8]
static const uint8_t REG_VBAT_L       = 0x35;
static const uint8_t REG_ICC_CHG      = 0x62;   // [4:0] charge current code
static const uint8_t REG_ITERM_CHG    = 0x63;   // bit4 enable, [3:0] termination current code
static const uint8_t REG_CV_CHG       = 0x64;   // [2:0] target voltage code
static const uint8_t REG_BAT_DET      = 0x68;   // bit0: battery detection
static const uint8_t REG_BAT_PERCENT  = 0xA4;
static const uint8_t REG_DC_ONOFF     = 0x80;   // bit0..4: DCDC1..5 enable
static const uint8_t REG_LDO_ONOFF0   = 0x90;   // bit0..3 ALDO1..4, 4..5 BLDO1..2, 6 CPUSLDO, 7 DLDO1
static const uint8_t REG_LDO_ONOFF1   = 0x91;   // bit0: DLDO2

// Li-ion open-circuit-voltage curve (resting cell). 0 % is placed at 3.30 V because
// below that the cell falls off a cliff and the system browns out under load.
struct CurvePt { uint16_t mv; uint8_t pct; };
static const CurvePt CURVE[] = {
  {3300,   0}, {3610,   5}, {3690,  10}, {3710,  15}, {3730,  20}, {3750,  25},
  {3770,  30}, {3790,  35}, {3800,  40}, {3820,  45}, {3840,  50}, {3850,  55},
  {3870,  60}, {3910,  65}, {3950,  70}, {3980,  75}, {4020,  80}, {4080,  85},
  {4110,  90}, {4150,  95}, {4200, 100},
};
static const int CURVE_N = sizeof(CURVE) / sizeof(CURVE[0]);

static bool rmw(uint8_t reg, uint8_t mask, uint8_t value) {
  uint8_t v;
  if (!i2cReadReg(AXP2101_I2C_ADDR, reg, v)) return false;
  v = (uint8_t)((v & ~mask) | (value & mask));
  return i2cWriteReg(AXP2101_I2C_ADDR, reg, v);
}

bool PmuManager::begin() {
  boardI2cBegin();
  _ok = false;
  if (!i2cProbe(AXP2101_I2C_ADDR)) {
    Serial.println("[PMU] AXP2101 not found at 0x34");
    return false;
  }
  uint8_t ic = 0;
  i2cReadReg(AXP2101_I2C_ADDR, REG_IC_TYPE, ic);

  // ADC channels, battery detection, fuel gauge
  rmw(REG_ADC_CTRL, 0x0D, 0x0D);          // VBAT | VBUS | VSYS
  rmw(REG_BAT_DET, 0x01, 0x01);
  rmw(REG_GAUGE_CTRL, 0x08, 0x08);

  // Charger for a 1S Li-ion/LiPo pack
  bool c1 = rmw(REG_CV_CHG,    0x07, PMU_CHARGE_TARGET_CODE);
  bool c2 = rmw(REG_ICC_CHG,   0x1F, PMU_CHARGE_CURRENT_CODE);
  bool c3 = rmw(REG_ITERM_CHG, 0x1F, 0x10 | PMU_TERM_CURRENT_CODE);   // enable + 25 mA
  // Discharge cutoff: stop before the cell is damaged
  bool c4 = rmw(REG_VOFF_SET,  0x07, (uint8_t)((PMU_VOFF_MV - 2600) / 100));
  if (!(c1 && c2 && c3 && c4)) Serial.println("[PMU] WARNING: charger/cutoff configuration write failed");

  // USB input limit: only lift the 100 mA setting, which cannot even run the watch (the cell would drain while
  // plugged in). 500 mA is what any USB port supplies. A higher value the chip already has is left alone.
  uint8_t iin = 0;
  if (i2cReadReg(AXP2101_I2C_ADDR, REG_IIN_LIM, iin)) {
    Serial.printf("[PMU] input limit code at boot: %u\n", (unsigned)(iin & 0x07));
    if ((iin & 0x07) == 0) rmw(REG_IIN_LIM, 0x07, 0x01);
  }

  // Outputs that have no net on the ESP32-S3-Touch-AMOLED-2.06 schematic. DCDC1 (3V3),
  // ALDO1..4 and DCDC5 are deliberately left exactly as they are.
  uint8_t dc = 0, l0 = 0, l1 = 0;
  i2cReadReg(AXP2101_I2C_ADDR, REG_DC_ONOFF, dc);
  i2cReadReg(AXP2101_I2C_ADDR, REG_LDO_ONOFF0, l0);
  i2cReadReg(AXP2101_I2C_ADDR, REG_LDO_ONOFF1, l1);
  Serial.printf("[PMU] rails at boot: 0x80=%02X 0x90=%02X 0x91=%02X\n", dc, l0, l1);
  rmw(REG_DC_ONOFF, 0x0E, 0x00);          // DCDC2..4
  rmw(REG_LDO_ONOFF0, 0xF0, 0x00);        // BLDO1/2, CPUSLDO, DLDO1
  rmw(REG_LDO_ONOFF1, 0x01, 0x00);        // DLDO2

  _ok = true;
  delay(120);                              // let the ADC settle: this first reading seeds the % shown after boot
  Serial.printf("[PMU] AXP2101 init OK (IC 0x%02X): charge 4.2V/300mA/term25mA, cutoff %u mV\n",
                ic, (unsigned)PMU_VOFF_MV);
  logStatus();
  for (int i = 0; i < 5 && !_pctValid; i++) {              // seed from the no-load reading NOW (before display/radios sag the cell)
    getBatteryPercent();
    if (!_pctValid) delay(40);
  }
  return true;
}

// Status registers are read with retries. If every attempt fails (bus busy / glitch) the
// caller keeps the LAST KNOWN state instead of treating the failure as "bit = 0".
static bool readRegRetry(uint8_t reg, uint8_t& out) {
  for (int i = 0; i < 3; i++) {
    if (i2cReadReg(AXP2101_I2C_ADDR, reg, out)) return true;
    delay(2);
  }
  return false;
}

bool PmuManager::batteryPresent() {
  uint8_t s = 0;
  if (!readRegRetry(REG_STATUS1, s)) return _lastPresent;
  bool p = (s & (1 << 3)) != 0;
  if (!p && _lastPresent) {                        // "absent" must be confirmed, never trusted from one read
    for (int i = 0; i < 2 && !p; i++) {
      delay(5);
      if (!readRegRetry(REG_STATUS1, s)) return _lastPresent;
      p = (s & (1 << 3)) != 0;
    }
  }
  _lastPresent = p;
  return p;
}

bool PmuManager::vbusPresent() {
  uint8_t s = 0;
  if (!readRegRetry(REG_STATUS1, s)) return _lastUsb;
  _lastUsb = (s & (1 << 5)) != 0;
  return _lastUsb;
}

bool PmuManager::isCharging() {
  uint8_t s = 0;
  if (!readRegRetry(REG_STATUS2, s)) return _lastChg;
  _lastChg = ((s >> 5) == 0x01);
  return _lastChg;
}

// Median of up to 5 ADC reads. Implausible values (ADC not ready reads ~0, bus garbage)
// are discarded, and fewer than 3 good samples means "no reading" (0).
uint16_t PmuManager::sampleMv() {
  uint16_t v[5];
  int n = 0;
  for (int i = 0; i < 5; i++) {
    uint8_t b[2];
    if (i2cReadRegs(AXP2101_I2C_ADDR, REG_VBAT_H, b, 2)) {
      uint16_t mv = (uint16_t)(((b[0] & 0x3F) << 8) | b[1]);
      if (mv >= 2500 && mv <= 4600) v[n++] = mv;
    }
    if (i < 4) delay(2);
  }
  if (n < 3) return 0;
  for (int i = 1; i < n; i++) {                    // tiny insertion sort -> median
    uint16_t k = v[i]; int j = i - 1;
    while (j >= 0 && v[j] > k) { v[j + 1] = v[j]; j--; }
    v[j + 1] = k;
  }
  return v[n / 2];
}

uint16_t PmuManager::getBatteryMv() {
  if (!_ok || !batteryPresent()) return 0;
  return sampleMv();
}

uint8_t PmuManager::getGaugePercent() {
  uint8_t p = 0;
  if (!_ok || !batteryPresent() || !readRegRetry(REG_BAT_PERCENT, p) || p > 100) return 255;
  return p;
}

uint8_t PmuManager::percentFromMv(float mv) const {
  if (mv <= CURVE[0].mv) return 0;
  if (mv >= CURVE[CURVE_N - 1].mv) return 100;
  for (int i = 1; i < CURVE_N; i++) {
    if (mv <= CURVE[i].mv) {
      float m0 = CURVE[i - 1].mv, m1 = CURVE[i].mv;
      float p0 = CURVE[i - 1].pct, p1 = CURVE[i].pct;
      return (uint8_t)(p0 + (mv - m0) * (p1 - p0) / (m1 - m0) + 0.5f);
    }
  }
  return 100;
}

uint8_t PmuManager::getBatteryPercent() {
  if (!_ok) return 0;

  // Several parts of the UI call this. Run the estimator at most once per ~4 s so the
  // "1 % per call" rate limit really is a rate limit, and return the cached value otherwise.
  uint32_t now = millis();
  if (_pctValid && (uint32_t)(now - _lastUpdMs) < 4000) return _pct;

  if (!batteryPresent()) {                         // absence is already confirmed by 3 reads
    _lastUpdMs = now;
    return vbusPresent() ? 100 : (_pctValid ? _pct : 0);
  }

  uint16_t mv = sampleMv();
  if (mv == 0) return _pct;                        // no trustworthy reading: keep the last value, retry next call
  _lastUpdMs = now;

  // Reject one-off spikes: a jump of >250 mV from the running average is ignored unless it persists.
  if (_haveMv && fabsf((float)mv - _emaMv) > 250.0f) {
    if (++_outliers < 3) return _pct;
    _emaMv = mv;                                   // it persisted: the cell really changed (load removed, charger plugged)
  }
  _outliers = 0;

  if (!_haveMv) { _emaMv = mv; _haveMv = true; }
  else          { _emaMv += ((float)mv - _emaMv) * 0.25f; }

  bool chg = isCharging();
  bool usb = vbusPresent();

  // While charging the terminal voltage sits above the open-circuit voltage.
  float v = _emaMv - (chg ? PMU_CHARGE_V_OFFSET_MV : 0);
  uint8_t target = percentFromMv(v);

  // NOTE: the AXP2101 fuel gauge is deliberately NOT blended in any more. It is not
  // calibrated for this pack, and averaging it only "when within 10 %" made the result
  // jump by several percent whenever the two drifted across that threshold.

  if (chg && target > 99) target = 99;
  // Charger finished: REG01[2:0]==4, or (older heuristic) on USB, not charging, cell high.
  uint8_t st2 = 0;
  bool done = usb && !chg && ((readRegRetry(REG_STATUS2, st2) && (st2 & 0x07) == 4) || _emaMv >= 4150);
  if (done) { _pct = 100; _pctValid = true; _riseCount = 0; return _pct; }   // 95..99 never reached 100 before

  if (!_pctValid) {
    _pct = target; _pctValid = true;
  } else if (chg) {
    _riseCount = 0;
    if (target > _pct) _pct++;                               // creep upwards while charging
    else if (target + 5 < _pct) _pct = target;               // large correction downwards
  } else {
    if (target < _pct) {                                     // fall: TIME-limited, not update-limited
      // v6.3: the estimator runs every ~4 s and used to drop 1 % per run, so a load spike
      // (screen on, WiFi AP, BLE burst: 50-150 mV of sag = 10-20 %) walked the display
      // 90 -> 80 -> 70 within a minute and then it climbed back. A real cell loses about
      // 1 % every few minutes, so: normally at most 1 % per 30 s; if the estimate is far
      // below what is shown (>=10 %), 1 % per 10 s so a genuinely flat cell still catches up.
      uint32_t gap = (_pct - target >= 10) ? 10000u : 30000u;
      if ((uint32_t)(now - _lastStepMs) >= gap) { _pct--; _lastStepMs = now; }
      _riseCount = 0;
    }
    else if (target > _pct + 5) {                            // big upward correction (e.g. after a charge):
      if (++_riseCount >= 3) { _pct = target; _riseCount = 0; }   // only when it persists, never from load-sag recovery
    } else _riseCount = 0;
  }
  return _pct;
}

void PmuManager::logStatus() {
  uint16_t mv = getBatteryMv();
  uint8_t st2 = 0;
  readRegRetry(REG_STATUS2, st2);
  Serial.printf("[PMU] chgstate=%u (2=CC 3=CV 4=done 5=idle)\n", (unsigned)(st2 & 0x07));
  Serial.printf("[PMU] vbat=%u mV  gauge=%d%%  shown=%u%%  charging=%d  usb=%d  battery=%d\n",
                mv, (int)((getGaugePercent() == 255) ? -1 : getGaugePercent()), (unsigned)_pct,
                isCharging() ? 1 : 0, vbusPresent() ? 1 : 0, batteryPresent() ? 1 : 0);

  // What the charger is doing. "bat=discharging" with usb=1 means the cell drains while plugged in.
  static const uint16_t IIN_MA[] = { 100, 500, 900, 1000, 1500, 2000 };
  static const char* DIR[] = { "idle", "charging", "discharging", "?" };
  uint8_t s2 = 0, iin = 0, vdpm = 0, adc = 0, ts = 0, th = 0, tl = 0;
  if (!(readRegRetry(REG_STATUS2, s2) && readRegRetry(REG_IIN_LIM, iin) && readRegRetry(REG_VINDPM, vdpm) &&
        readRegRetry(REG_ADC_CTRL, adc) && readRegRetry(REG_TS_CTRL, ts) && readRegRetry(REG_TS_H, th) &&
        readRegRetry(REG_TS_H + 1, tl))) return;
  const unsigned lim = iin & 0x07, dir = (s2 >> 5) & 0x03;
  Serial.printf("[PMU] bat=%s iin_limit=%u mA vindpm=%u mV ts_adc_on=%u ts_ctrl=0x%02X ts_raw=%u\n",
                DIR[dir], lim < 6 ? (unsigned)IIN_MA[lim] : 0u, 3880u + 80u * (vdpm & 0x0F),
                (unsigned)((adc >> 1) & 1), (unsigned)ts, (unsigned)(((th & 0x3F) << 8) | tl));
}

bool PmuManager::powerOff() {
  if (!_ok) return false;
  Serial.println("[PMU] power-off: switching all rails off");
  Serial.flush();
  // v6.2: the write is VERIFIED and retried. rmw() silently gives up if one I2C
  // transfer fails (touch/other tasks share the bus), which would leave the watch
  // running and drop into the deep-sleep fallback (rails stay on = battery drain).
  for (int attempt = 0; attempt < 5; attempt++) {
    if (rmw(REG_COMMON_CFG, 0x01, 0x01)) { Serial.printf("[PMU] shutdown bit written (attempt %d)\n", attempt + 1); break; }
    delay(20);
  }
  delay(1500);                                     // rails drop within milliseconds; if we are
                                                   // still alive the caller falls back
  Serial.println("[PMU] STILL RUNNING after shutdown write (USB/charger present, or PMU refused)");
  return false;
}
