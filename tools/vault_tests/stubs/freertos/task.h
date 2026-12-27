#pragma once
#include "FreeRTOS.h"
inline void vTaskDelay(TickType_t) {}
inline void vTaskDelete(TaskHandle_t) {}
// Tasks run to completion on the caller (the host has one serial stream).
inline TaskHandle_t xTaskCreateStatic(TaskFunction_t fn, const char*, uint32_t, void* arg, int, StackType_t*, StaticTask_t*) { fn(arg); return (TaskHandle_t)1; }
inline BaseType_t xTaskCreate(TaskFunction_t fn, const char*, uint32_t, void* arg, int, TaskHandle_t*) { fn(arg); return pdPASS; }
