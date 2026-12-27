// Host implementation of os_port.h for the test rig (virtual clock, deterministic RNG).
#include "os/os_port.h"
#include <mutex>
#include <stdio.h>
#include <stdlib.h>

uint32_t g_os_ms = 1000;
int64_t  g_os_utc = 0;
static OsUtcFn s_utc = nullptr;
uint32_t os_millis() { return g_os_ms; }
void os_random_bytes(uint8_t* o, size_t n) { for (size_t i = 0; i < n; i++) o[i] = (uint8_t)rand(); }
void os_logf(const char* f, ...) { if (!getenv("OS_LOG")) return; va_list a; va_start(a, f); vprintf(f, a); printf("\n"); va_end(a); }
void os_set_utc_source(OsUtcFn fn) { s_utc = fn; }
int64_t os_utc_now() { return s_utc ? s_utc() : g_os_utc; }
struct OsMutex { std::recursive_mutex m; };
OsMutex* os_mutex_new() { return new OsMutex(); }
void os_mutex_lock(OsMutex* m) { m->m.lock(); }
void os_mutex_unlock(OsMutex* m) { m->m.unlock(); }
size_t os_heap_free() { return 0; }
void* os_alloc_bulk(size_t n) { return malloc(n); }
void os_free_bulk(void* p) { free(p); }
