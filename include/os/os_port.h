#pragma once
// ═══════════════════════════════════════════════════════════════════════════════
//  os_port.h — the ONLY platform seam of WatchOS.
//  Everything in src/os, src/services and src/apps is written against this header
//  (+ LVGL + the UxBackend), so the same sources build for the ESP32-S3 firmware
//  and for the host test rig (tools/os_harness).
// ═══════════════════════════════════════════════════════════════════════════════
#include <stdint.h>
#include <stddef.h>
#include <stdarg.h>

#if defined(ARDUINO) || defined(ESP_PLATFORM)
  #define OS_DEVICE 1
#else
  #define OS_DEVICE 0
#endif

uint32_t os_millis();                                   // monotonic, wraps at 2^32 (use differences)
void     os_random_bytes(uint8_t* out, size_t n);       // hardware RNG on device
void     os_logf(const char* fmt, ...) __attribute__((format(printf, 1, 2)));

// UTC seconds since 1970, or 0 when the RTC has not been set. The runtime wires the real RTC in.
typedef int64_t (*OsUtcFn)();
void     os_set_utc_source(OsUtcFn fn);
int64_t  os_utc_now();

// Recursive mutex (FreeRTOS on device, std::recursive_mutex on host).
struct OsMutex;
OsMutex* os_mutex_new();
void     os_mutex_lock(OsMutex* m);
void     os_mutex_unlock(OsMutex* m);
struct OsLock {
  OsMutex* m;
  explicit OsLock(OsMutex* mm) : m(mm) { os_mutex_lock(m); }
  ~OsLock() { os_mutex_unlock(m); }
  OsLock(const OsLock&) = delete;
  OsLock& operator=(const OsLock&) = delete;
};

// Free internal heap in bytes (0 on host) — used by the app-host leak guard.
size_t   os_heap_free();

// Bulk (large, long-lived) buffers: PSRAM on device so internal RAM stays free for DMA/BLE; plain malloc on host.
void* os_alloc_bulk(size_t n);
void  os_free_bulk(void* p);
