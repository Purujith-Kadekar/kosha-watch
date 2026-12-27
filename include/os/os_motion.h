#pragma once
// ═══════════════════════════════════════════════════════════════════════════════
//  os_motion.h — wrist raise / flip-to-wake from the QMI8658 accelerometer.
//
//  The accelerometer is POLLED (20 Hz, only while the caller asks), not interrupt driven: deciding that a wrist was
//  raised needs to know where it was BEFORE it moved, and the CPU does not light-sleep in this build anyway.
//
//  Watch frame used here (accelerometer reads +1 g on the axis that points UP):
//      +x = towards 3 o'clock, +y = towards 12 o'clock, +z = out of the glass.
//  On this board the chip is mounted with its X towards 12 o'clock, its Y towards 3 o'clock and its Z out of the
//  BACK (the mount matrix in Tactility's waveshare-s3-touch-amoled-206 device tree). Not yet confirmed on our watch:
//  build with -DOS_MOTION_LOG=1; lying face up it must print z close to +1.
// ═══════════════════════════════════════════════════════════════════════════════
#include <stdint.h>

#ifndef OS_MOTION_SIGN_Y
#define OS_MOTION_SIGN_Y   1     // sign of chip X, which points to 12 o'clock
#endif
#ifndef OS_MOTION_SIGN_Z
#define OS_MOTION_SIGN_Z  (-1)   // chip +Z points into the watch
#endif
#ifndef OS_MOTION_LOG
#define OS_MOTION_LOG      0     // 1: print the watch-frame reading twice a second while sampling
#endif

// Chip reading (g) -> watch frame.
inline void os_motion_map(float cx, float cy, float cz, float& x, float& y, float& z) {
  x = cy; y = OS_MOTION_SIGN_Y * cx; z = OS_MOTION_SIGN_Z * cz;
}

// Pure gesture logic (host-tested). A "raise" = the watch was clearly NOT in a viewing pose, and within
// kMaxTurnMs it is in one and holding still. Typing with the screen up never leaves the viewing pose.
class OsRaiseDetector {
public:
  static const uint32_t kMaxGapMs      = 500;    // a longer pause between samples forgets the history
  static const uint32_t kMaxTurnMs     = 600;    // from clearly-away to viewing (the last part of the turn)
  static const uint32_t kRefractoryMs  = 1500;   // debounce between two raises
  static const int      kAwaySamples   = 2;      // a single jolt does not arm
  static const int      kHoldSamples   = 3;      // ~150 ms steady in the viewing pose

  static bool isViewing(float x, float y, float z);
  static bool isAway(float x, float y, float z);
  void reset();
  // t = milliseconds, x/y/z in g (watch frame). true exactly once per raise.
  bool feed(uint32_t t, float x, float y, float z);

private:
  bool _have = false, _armed = false, _fired = false;
  uint32_t _last = 0, _lastAway = 0, _lastFire = 0;
  int _away = 0, _hold = 0;
  float _px = 0, _py = 0, _pz = 0;
};

bool os_motion_begin();              // false: no IMU
bool os_motion_take_raise_event();   // call every loop while the screen is dark / AOD; rate-limits itself
