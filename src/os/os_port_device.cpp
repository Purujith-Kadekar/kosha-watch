// Device implementation of os_port.h (ESP32-S3 / Arduino-ESP32 / FreeRTOS). Compiles to nothing on the host.
#include "os/os_port.h"
#if OS_DEVICE
#include <Arduino.h>
#include <esp_system.h>
#include <esp_heap_caps.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <stdio.h>

static OsUtcFn s_utc = nullptr;
uint32_t os_millis() { return millis(); }
void os_random_bytes(uint8_t* out, size_t n) { esp_fill_random(out, n); }       // hardware RNG (true random while the radio is on)
void os_logf(const char* fmt, ...) {
  char b[160]; va_list a; va_start(a, fmt); vsnprintf(b, sizeof b, fmt, a); va_end(a);
  Serial.println(b);
}
void os_set_utc_source(OsUtcFn fn) { s_utc = fn; }
int64_t os_utc_now() { return s_utc ? s_utc() : 0; }

struct OsMutex { SemaphoreHandle_t h; };
OsMutex* os_mutex_new() { OsMutex* m = new OsMutex(); m->h = xSemaphoreCreateRecursiveMutex(); return m; }
void os_mutex_lock(OsMutex* m) { xSemaphoreTakeRecursive(m->h, portMAX_DELAY); }
void os_mutex_unlock(OsMutex* m) { xSemaphoreGiveRecursive(m->h); }

size_t os_heap_free() { return heap_caps_get_free_size(MALLOC_CAP_INTERNAL); }
void* os_alloc_bulk(size_t n) {
  void* p = heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);      // PSRAM keeps internal RAM free for BLE/DMA
  return p ? p : heap_caps_malloc(n, MALLOC_CAP_8BIT);
}
void os_free_bulk(void* p) { heap_caps_free(p); }
#endif
