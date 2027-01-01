#include "os/os_radio.h"

OsRadio osRadio;

void OsRadio::schedule() { _restore = true; _armed = false; _delay = SETTLE_MS; _tries = 0; }

bool OsRadio::acquire(OsRadioUser u) {
  _holders |= (uint8_t)u;
  _restore = false;
  if (!_b) return true;
  if (_b->isRunning() || _b->resumeBusy()) _b->end();   // end() waits for a resume() that is still in flight
  return !_b->isRunning() && !_b->resumeBusy();   // a start-up still in flight is not "down"
}

void OsRadio::release(OsRadioUser u) {
  if (!(_holders & (uint8_t)u)) return;
  _holders &= (uint8_t)~(uint8_t)u;
  if (!_holders && _on) schedule();        // not at once: Dashboard -> AP would start and stop the stack for nothing
}

bool OsRadio::setBluetooth(bool on) {
  if (_holders) return false;
  _on = on;
  _restore = false;
  _offArmed = false;
  if (!_b) return true;
  _b->setDiscoverable(on);                 // at once; tick() stops an unused stack later
  if (on && !_b->isRunning()) { schedule(); _delay = 0; }
  return true;
}

void OsRadio::tick(uint32_t now) {
  if (!_on && !_holders && _b && _b->isRunning() && !_b->resumeBusy()) {
    // Off and left off: a loaded controller keeps the 40 MHz crystal powered through light sleep.
    if (!_offArmed) { _offArmed = true; _offAt = now; }
    else if ((uint32_t)(now - _offAt) >= OFF_STOP_MS) { _offArmed = false; _b->end(); }
    return;
  }
  _offArmed = false;
  if (!_restore || _holders || !_b) return;
  if (!_armed) { _armed = true; _due = now + _delay; }
  if (_b->isRunning()) { _restore = false; _b->setDiscoverable(_on); return; }
  if (_b->resumeBusy() || (int32_t)(now - _due) < 0) return;
  if (_tries == 1) _failed = true;          // the first attempt did not bring the stack up
  _b->resume();
  _delay = _tries < 4 ? (2000u << _tries) : RETRY_MAX_MS;
  if (_tries < 255) _tries++;
  _due = now + _delay;
}
