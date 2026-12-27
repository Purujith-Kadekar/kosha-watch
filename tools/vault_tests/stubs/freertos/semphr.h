#pragma once
#include <mutex>
#include <chrono>
#include <stdio.h>
#include <stdlib.h>
#include "FreeRTOS.h"
typedef std::recursive_timed_mutex* SemaphoreHandle_t;
inline SemaphoreHandle_t xSemaphoreCreateRecursiveMutex() { return new std::recursive_timed_mutex; }
inline void vSemaphoreDelete(SemaphoreHandle_t m) { delete m; }
// A wait that never ends on the watch is a test failure here.
inline int xSemaphoreTakeRecursive(SemaphoreHandle_t m, TickType_t) {
  if (!m->try_lock_for(std::chrono::seconds(3))) { fprintf(stderr, "DEADLOCK: vault mutex never released\n"); _Exit(42); }
  return pdPASS;
}
inline int xSemaphoreGiveRecursive(SemaphoreHandle_t m) { m->unlock(); return pdPASS; }
