// Host shim: firmware-side services the UI references but that don't exist on
// a PC build. Keep the behaviour visible (printf) so screenshots of the UI
// also exercise the haptic call paths.
#include "haptic_manager.h"
#include "serial_protocol.h"   // stub (stubs/modeinfo_deps/): host face of SerialProtocol
#include <stdio.h>

HapticManager haptics;
static bool s_alert = false;

void HapticManager::begin() { _begun = true; }
void HapticManager::play(UxHaptic kind) {
  static const char* NAMES[] = {"Tick", "Click", "Back", "Ok", "Error", "Lock", "Off"};
  if (!_begun || !_enabled) return;
  printf("[haptic] %s\n", NAMES[(int)kind]);
}
void HapticManager::stop() { s_alert = false; }
void HapticManager::startAlert() { if (!_begun) return; s_alert = true; printf("[haptic] ALERT start\n"); }
void HapticManager::stopAlert() { if (s_alert) printf("[haptic] ALERT stop\n"); s_alert = false; }
void HapticManager::alertOnce() { if (_begun) printf("[haptic] ALERT once\n"); }
bool HapticManager::alerting() const { return s_alert; }

// ux_modeinfo.cpp's dashboard tick asks the real SerialProtocol (defined in
// ux_runtime.cpp:638 on device) whether a session is established. On host a
// static stub instance plays that role — the code path runs, the answer is
// always "no session", same as an idle device.
static SerialProtocol s_hostSerial;
SerialProtocol* uxRuntimeSerial() { return &s_hostSerial; }
