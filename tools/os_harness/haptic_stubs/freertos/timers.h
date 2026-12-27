#pragma once
typedef void* TimerHandle_t;
typedef void (*TimerCallbackFunction_t)(TimerHandle_t);
#define pdPASS 1
#define pdFALSE 0
#define pdMS_TO_TICKS(ms) (ms)
TimerHandle_t xTimerCreate(const char*, unsigned, int, void*, TimerCallbackFunction_t);
int xTimerChangePeriod(TimerHandle_t, unsigned, unsigned);
int xTimerStop(TimerHandle_t, unsigned);
