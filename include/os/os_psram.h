#pragma once
// Zero-initialised objects that need not live in internal RAM. The wake word engine needs that RAM.
#if defined(ESP_PLATFORM)
#include <esp_attr.h>
#define OS_PSRAM_BSS EXT_RAM_BSS_ATTR
#else
#define OS_PSRAM_BSS
#endif
