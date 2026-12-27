#pragma once
#include "ff.h"
#include "Arduino.h"
esp_err_t esp_vfs_fat_register(const char* base, const char* drive, size_t max_files, FATFS** out);
