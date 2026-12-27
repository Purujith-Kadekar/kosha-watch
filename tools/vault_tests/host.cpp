#include "Arduino.h"
#include "SD.h"
#include "Preferences.h"
#include "sd_manager.h"
uint32_t g_millis = 1000;
HostSerial Serial;
HostEsp ESP;
HostSD SD;
std::string g_sdRoot = ".";
bool g_sdWriteFail = false, g_sdOpenFail = false;
std::map<std::string, std::string> g_nvs;
bool SdManager::begin() { _ok = true; return true; }
SdManager sd;
