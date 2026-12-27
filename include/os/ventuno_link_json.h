#pragma once
// ArduinoJson allocator that keeps parse trees out of internal RAM (BLE and vault saves need it).
#include <ArduinoJson.h>
#include <stdlib.h>
#include "os/os_port.h"
#if OS_DEVICE
#include <esp_heap_caps.h>
#endif

struct VlPsramAllocator : ArduinoJson::Allocator {
  void* allocate(size_t n) override { return os_alloc_bulk(n); }
  void  deallocate(void* p) override { os_free_bulk(p); }
  void* reallocate(void* p, size_t n) override {
#if OS_DEVICE
    void* q = heap_caps_realloc(p, n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return q ? q : realloc(p, n);
#else
    return realloc(p, n);
#endif
  }
  static VlPsramAllocator* instance() { static VlPsramAllocator a; return &a; }
};
