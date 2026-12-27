// Host-compile stub: only the surface ux_modeinfo.cpp uses (see harness notes).
#pragma once
#include <stdbool.h>
class APModeManager {
public:
  static APModeManager& getInstance() { static APModeManager i; return i; }
  bool isActive() const { return false; }
  const char* ssid() const { return "SecureVault-1A2B"; }
  const char* wpa2Password() const { return "Xk7#mQ2v"; }
  const char* code() const { return "482913"; }
  bool regenerateCredentials() { return true; }
};
