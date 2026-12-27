#pragma once
#include <stdint.h>
#include <stddef.h>
#include <sys/random.h>
inline void esp_fill_random(void* b, size_t n) { (void)!getrandom(b, n, 0); }
inline uint32_t esp_random() { uint32_t v; esp_fill_random(&v, sizeof v); return v; }
