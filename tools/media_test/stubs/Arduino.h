#pragma once
#include <stdint.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
struct SerialStub { void printf(const char* f, ...) { va_list a; va_start(a, f); vprintf(f, a); va_end(a); } void println(const char* s) { puts(s); } };
inline SerialStub Serial;
typedef int esp_err_t;
#define ESP_OK 0
#define ESP_ERR_INVALID_STATE 0x103
inline const char* esp_err_to_name(esp_err_t e) { return e ? "ERR" : "OK"; }
