#include "os/stopwatch.h"
void Stopwatch::start(uint32_t now) { if (!_run) { _run = true; _t0 = now; } }
void Stopwatch::stop(uint32_t now) { if (_run) { _acc += (uint32_t)(now - _t0); _run = false; } }
void Stopwatch::reset() { _run = false; _acc = 0; _nl = 0; _lapsTotal = 0; _lastLap = 0; }
void Stopwatch::lap(uint32_t now) {
  if (!_run) return;
  uint32_t e = elapsed(now);
  if (_nl < 20) _laps[_nl++] = e - _lastLap; else { for (int i = 1; i < 20; i++) _laps[i - 1] = _laps[i]; _laps[19] = e - _lastLap; }
  _lastLap = e;
  _lapsTotal++;
}
