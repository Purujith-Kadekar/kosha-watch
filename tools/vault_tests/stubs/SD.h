#pragma once
// SD card backed by a host directory, with write-failure injection.
#include <stdio.h>
#include <sys/stat.h>
#include <memory>
#include <string>
#define FILE_READ "r"
#define FILE_WRITE "w"
extern std::string g_sdRoot;
extern bool g_sdWriteFail;    // every write returns 0, like a pulled or full card
extern bool g_sdOpenFail;
class File {
  std::shared_ptr<FILE> f;
public:
  File() {}
  File(FILE* p) { if (p) f.reset(p, fclose); }
  explicit operator bool() const { return (bool)f; }
  size_t read(uint8_t* d, size_t n) { return f ? fread(d, 1, n, f.get()) : 0; }
  int read() { return f ? fgetc(f.get()) : -1; }
  size_t write(const uint8_t* d, size_t n) { if (!f || g_sdWriteFail) return 0; size_t w = fwrite(d, 1, n, f.get()); fflush(f.get()); return w; }
  bool seek(uint32_t p) { return f && fseek(f.get(), p, SEEK_SET) == 0; }
  uint32_t position() { return f ? ftell(f.get()) : 0; }
  uint32_t size() { if (!f) return 0; long p = ftell(f.get()); fseek(f.get(), 0, SEEK_END); long s = ftell(f.get()); fseek(f.get(), p, SEEK_SET); return s; }
  int available() { return f ? (int)(size() - position()) : 0; }
  void flush() { if (f) fflush(f.get()); }
  void close() { f.reset(); }
};
struct HostSD {
  std::string path(const char* p) { return g_sdRoot + p; }
  bool exists(const char* p) { struct stat st; return stat(path(p).c_str(), &st) == 0; }
  bool remove(const char* p) { return ::remove(path(p).c_str()) == 0; }
  bool rename(const char* a, const char* b) { return ::rename(path(a).c_str(), path(b).c_str()) == 0; }
  File open(const char* p, const char* mode = FILE_READ) {
    if (g_sdOpenFail) return File();
    std::string m = mode;
    if (m == "w" && g_sdWriteFail) return File();
    return File(fopen(path(p).c_str(), m == "w" ? "w+b" : m == "r" ? "rb" : "r+b"));
  }
};
extern HostSD SD;
