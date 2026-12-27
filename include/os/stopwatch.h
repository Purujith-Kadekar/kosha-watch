#pragma once
// stopwatch.h — stopwatch + countdown timer logic on the monotonic ms clock (wrap-safe). UI-free.
// Stopwatch is used by the UI task only. CountdownTimer is also serviced by the loop task, so it locks itself.
#include <stdint.h>
#include <mutex>
class Stopwatch {
public:
  void start(uint32_t now); void stop(uint32_t now); void reset(); void lap(uint32_t now);
  bool running() const { return _run; }
  uint32_t elapsed(uint32_t now) const { return _acc + (_run ? (uint32_t)(now - _t0) : 0); }
  int laps() const { return _nl; }                          // laps kept (the newest 20)
  uint32_t lapAt(int i) const { return _laps[i]; }          // split time of lap i (ms since the previous lap)
  int lapNumber(int i) const { return _lapsTotal - _nl + i + 1; }   // 1-based number as the user counted it
private:
  bool _run = false; uint32_t _t0 = 0, _acc = 0, _lastLap = 0; uint32_t _laps[20]; int _nl = 0, _lapsTotal = 0;
};
class CountdownTimer {
public:
  void set(uint32_t totalMs) { Lk l(_m); _total = totalMs; _left = totalMs; _run = false; _alert = false; }
  void start(uint32_t now) { Lk l(_m); if (_left) { _run = true; _t0 = now; _alert = false; } }
  // Pausing at (or after) zero is ignored, so a late tap cannot swallow the "finished" alert.
  void pause(uint32_t now) { Lk l(_m); if (_run) { uint32_t r = left_(now); if (r) { _left = r; _run = false; } } }
  void reset() { Lk l(_m); _left = _total; _run = false; _alert = false; }
  bool running() const { Lk l(_m); return _run; }
  uint32_t remaining(uint32_t now) const { Lk l(_m); return left_(now); }
  bool takeFired(uint32_t now) { Lk l(_m); if (_run && left_(now) == 0) { _run = false; _left = 0; _alert = true; return true; } return false; }
  bool takeAlert() { Lk l(_m); bool a = _alert; _alert = false; return a; }   // UI side: true once per finished countdown
  uint32_t total() const { Lk l(_m); return _total; }
private:
  typedef std::lock_guard<std::mutex> Lk;
  uint32_t left_(uint32_t now) const {
    if (!_run) return _left;
    int32_t e = (int32_t)(now - _t0);                       // negative: `now` was read just before another task started us
    if (e < 0) e = 0;
    return (uint32_t)e >= _left ? 0 : _left - (uint32_t)e;
  }
  mutable std::mutex _m;
  bool _run = false, _alert = false; uint32_t _total = 0, _left = 0, _t0 = 0;
};
