#pragma once
/* Replaces arduino-libhelix's C++ allocator: the decoder state (~24 KB) goes to PSRAM on the device. */
#include <stdlib.h>
#if defined(ESP_PLATFORM)
#include <esp_heap_caps.h>
static inline void* helix_malloc(int n) {
  void* p = heap_caps_malloc((size_t)n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  return p ? p : heap_caps_malloc((size_t)n, MALLOC_CAP_8BIT);
}
static inline void helix_free(void* p) { heap_caps_free(p); }
#else
static inline void* helix_malloc(int n) { return malloc((size_t)n); }
static inline void helix_free(void* p) { free(p); }
#endif
