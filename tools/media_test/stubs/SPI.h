#pragma once
#define HSPI 3
struct SPIClass { SPIClass(int = 0) {} void begin(int, int, int, int) {} };
