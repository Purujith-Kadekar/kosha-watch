#pragma once
// mode_policy.h — the two decisions of the BLE / Dashboard / AP switcher that do not need hardware (host-tested).

// A mode is requested while a switch towards `pending` is still running. Asking for `pending` again
// cancels whatever had been queued behind it.
template <class M> inline void modeQueueRequest(M want, M pending, M& queued, bool& queuedValid) {
  queuedValid = want != pending;
  if (queuedValid) queued = want;
}

// Which mode to start after `wanted` failed: the previous one, or `ble` if there is nothing else to try.
// `ble` cannot fail to start, and returning it ends the retry chain.
template <class M> inline M modeAfterFailure(M prev, M wanted, M ble, bool alreadyFellBack) {
  return (!alreadyFellBack && prev != wanted) ? prev : ble;
}
