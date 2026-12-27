#pragma once
// Just enough of Arduino + FreeRTOS to run src/haptic_manager.cpp on a PC (test_haptic.cpp).
#include <stdint.h>
#define HIGH 1
#define LOW 0
#define OUTPUT 1
void pinMode(int, int); void digitalWrite(int, int); uint32_t millis();
