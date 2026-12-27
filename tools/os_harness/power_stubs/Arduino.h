#pragma once
// Minimal Arduino stand-in for test_power.cpp only.
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
extern uint32_t g_ms;
inline uint32_t millis() { return g_ms; }
inline void delay(uint32_t ms) { g_ms += ms; }
struct FakeSerial { void printf(const char*, ...) {} void println(const char*) {} void flush() {} };
[[maybe_unused]] static FakeSerial Serial;
