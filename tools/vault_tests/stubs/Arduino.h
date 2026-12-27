#pragma once
// Host stand-ins for the Arduino core: just what the vault and serial code use.
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <unistd.h>
#include <poll.h>
#include <string>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
class String : public std::string {
public:
  String() {}
  String(const char* s) : std::string(s ? s : "") {}
  String(const std::string& s) : std::string(s) {}
  using std::string::operator=;
  size_t write(uint8_t c) { push_back((char)c); return 1; }
  size_t write(const uint8_t* p, size_t n) { append((const char*)p, n); return n; }
  int indexOf(char c, int from = 0) const { auto p = find(c, from); return p == npos ? -1 : (int)p; }
  String substring(int a) const { return String(substr(a)); }
  String substring(int a, int b) const { return String(substr(a, b - a)); }
  void trim() { while (size() && isspace((unsigned char)back())) pop_back(); size_t i = 0; while (i < size() && isspace((unsigned char)(*this)[i])) i++; erase(0, i); }
  void toLowerCase() { for (auto& c : *this) c = tolower((unsigned char)c); }
  bool startsWith(const char* p) const { return rfind(p, 0) == 0; }
  bool endsWith(const char* p) const { size_t n = strlen(p); return size() >= n && compare(size() - n, n, p) == 0; }
};
extern uint32_t g_millis;
inline uint32_t millis() { return g_millis; }
inline void delay(uint32_t ms) { g_millis += ms; }
#define HSPI 2
inline void yield() {}
struct HostSerial {
  int peeked = -1;
  bool eof = false;
  int available() {
    if (peeked >= 0) return 1;
    pollfd p{0, POLLIN, 0};
    if (poll(&p, 1, 0) <= 0) return 0;
    unsigned char c;
    if (::read(0, &c, 1) != 1) { eof = true; return 0; }
    peeked = c; return 1;
  }
  int read() { if (!available()) return -1; int c = peeked; peeked = -1; return c; }
  size_t write(const uint8_t* d, size_t n) { size_t o = 0; while (o < n) { ssize_t w = ::write(1, d + o, n - o); if (w <= 0) break; o += w; } return o; }
  void flush() {}
  void printf(const char* f, ...) { if (!getenv("VT_LOG")) return; va_list a; va_start(a, f); vfprintf(stderr, f, a); va_end(a); }
  void println(const char* s = "") { printf("%s\n", s); }
};
extern HostSerial Serial;
struct HostEsp { uint32_t freeHeap = 150000; uint32_t getFreeHeap() { return freeHeap; } uint32_t getFreePsram() { return 4000000; } };
extern HostEsp ESP;
#if !defined(__APPLE__) && !(defined(__GLIBC__) && (__GLIBC__ > 2 || __GLIBC_MINOR__ >= 38))
inline size_t strlcpy(char* d, const char* s, size_t n) { size_t l = strlen(s); if (n) { size_t c = l < n - 1 ? l : n - 1; memcpy(d, s, c); d[c] = 0; } return l; }
#endif
