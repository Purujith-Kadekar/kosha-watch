// The one copy of the minimp3 decoder (shared with the music player), plus the encoder's allocator.
#define MINIMP3_ONLY_MP3
#define MINIMP3_IMPLEMENTATION
#include "minimp3.h"
#include "os/mp3_codec.h"
#include "os/os_port.h"
#include <string.h>
#if OS_DEVICE
#include <esp_timer.h>
uint64_t mp3_micros() { return (uint64_t)esp_timer_get_time(); }
#else
#include <time.h>
uint64_t mp3_micros() { timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000000u + t.tv_nsec / 1000; }
#endif

static size_t s_allocated = 0;
size_t mp3enc_ram_bytes() { return s_allocated; }
void mp3enc_ram_reset() { s_allocated = 0; }
void* shine_alloc(size_t n) {
  void* p = os_alloc_bulk(n);      // released with free(), which also frees PSRAM blocks on the ESP32
  if (p) { memset(p, 0, n); s_allocated += n; }
  return p;
}
