#pragma once
#include <map>
#include <string>
#include "Arduino.h"
extern std::map<std::string, std::string> g_nvs;
class Preferences {
  std::string ns;
  std::string k(const char* key) { return ns + "/" + key; }
public:
  bool begin(const char* n, bool = false) { ns = n; return true; }
  void end() {}
  void clear() { for (auto it = g_nvs.begin(); it != g_nvs.end();) it = it->first.rfind(ns + "/", 0) == 0 ? g_nvs.erase(it) : ++it; }
  bool isKey(const char* key) { return g_nvs.count(k(key)); }
  bool getBool(const char* key, bool d = false) { return isKey(key) ? g_nvs[k(key)] == "1" : d; }
  void putBool(const char* key, bool v) { g_nvs[k(key)] = v ? "1" : "0"; }
  unsigned getUInt(const char* key, unsigned d = 0) { return isKey(key) ? (unsigned)strtoul(g_nvs[k(key)].c_str(), 0, 10) : d; }
  void putUInt(const char* key, unsigned v) { g_nvs[k(key)] = std::to_string(v); }
  uint8_t getUChar(const char* key, uint8_t d = 0) { return (uint8_t)getUInt(key, d); }
  void putUChar(const char* key, uint8_t v) { putUInt(key, v); }
  String getString(const char* key, const char* d = "") { return isKey(key) ? String(g_nvs[k(key)]) : String(d); }
  void putString(const char* key, const char* v) { g_nvs[k(key)] = v; }
};
