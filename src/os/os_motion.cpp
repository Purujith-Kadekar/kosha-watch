// Wrist raise detection. See os/os_motion.h.
#include "os/os_motion.h"
#include "os/os_port.h"
#include <math.h>
#if OS_DEVICE
#include <Arduino.h>
#include "imu_manager.h"
#endif

bool OsRaiseDetector::isViewing(float x, float y, float z) {
  return z >= 0.55f && fabsf(x) <= 0.55f && y >= -0.35f && y <= 0.85f;
}
bool OsRaiseDetector::isAway(float x, float y, float z) {      // deliberately not !isViewing: the gap is hysteresis
  return z < 0.35f || fabsf(x) > 0.75f || y < -0.55f;
}
void OsRaiseDetector::reset() { _have = _armed = false; _away = _hold = 0; }

bool OsRaiseDetector::feed(uint32_t t, float x, float y, float z) {
  if (_have && (uint32_t)(t - _last) > kMaxGapMs) reset();
  const float jerk = _have ? fabsf(x - _px) + fabsf(y - _py) + fabsf(z - _pz) : 9.0f;
  _have = true; _last = t; _px = x; _py = y; _pz = z;

  const float mag = sqrtf(x * x + y * y + z * z);
  if (mag < 0.75f || mag > 1.25f) { _hold = 0; return false; }   // accelerating: gravity direction unreadable

  if (isAway(x, y, z)) {
    _hold = 0;
    if (++_away >= kAwaySamples) { _away = kAwaySamples; _armed = true; _lastAway = t; }
    return false;
  }
  _away = 0;
  if (!_armed) return false;
  const bool view = isViewing(x, y, z);
  if ((!view || _hold == 0) && (uint32_t)(t - _lastAway) > kMaxTurnMs) { _armed = false; return false; }   // too slow: drift, not a raise
  if (!view) { _hold = 0; return false; }
  _hold = jerk < 0.35f ? _hold + 1 : 1;
  if (_hold < kHoldSamples) return false;
  _armed = false; _hold = 0;
  if (_fired && (uint32_t)(t - _lastFire) < kRefractoryMs) return false;
  _fired = true; _lastFire = t;
  return true;
}

#if OS_DEVICE
namespace {
const uint32_t kPeriodMs = 50, kBackoffMs = 1000;
ImuManager s_imu;
OsRaiseDetector s_det;
uint32_t s_next = 0;
uint8_t s_fails = 0;
}

bool os_motion_begin() { s_det.reset(); return s_imu.begin(); }

bool os_motion_take_raise_event() {
  if (!s_imu.isOK()) return false;
  uint32_t now = millis();
  if ((int32_t)(now - s_next) < 0) return false;
  s_next = now + kPeriodMs;
  if (!s_imu.readAccel()) {                        // a bad bus must not be hammered: each failure re-inits I2C
    if (s_fails < 5) s_fails++; else s_next = now + kBackoffMs;
    return false;
  }
  s_fails = 0;
  float x, y, z;
  os_motion_map(s_imu.rawX() / 16384.0f, s_imu.rawY() / 16384.0f, s_imu.rawZ() / 16384.0f, x, y, z);
#if OS_MOTION_LOG
  static uint32_t lastLog = 0;
  if (now - lastLog >= 500) {
    lastLog = now;
    Serial.printf("[MOTION] x=%+.2f y=%+.2f z=%+.2f view=%d away=%d\n", x, y, z,
                  OsRaiseDetector::isViewing(x, y, z), OsRaiseDetector::isAway(x, y, z));
  }
#endif
  if (!s_det.feed(now, x, y, z)) return false;
  Serial.printf("[MOTION] raise x=%+.2f y=%+.2f z=%+.2f t=%lu\n", x, y, z, (unsigned long)now);
  return true;
}
#else
bool os_motion_begin() { return false; }
bool os_motion_take_raise_event() { return false; }
#endif
