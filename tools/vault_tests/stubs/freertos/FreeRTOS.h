#pragma once
#include <stdint.h>
typedef uint32_t TickType_t; typedef int BaseType_t; typedef uint8_t StackType_t;
struct StaticTask_t { int x; }; typedef void* TaskHandle_t; typedef void (*TaskFunction_t)(void*);
#define portMAX_DELAY 0xFFFFFFFFu
#define pdPASS 1
#define pdMS_TO_TICKS(x) (x)
#define portTICK_PERIOD_MS 1
