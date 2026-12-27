#pragma once
// RAM-backed card
#include <stdint.h>
#include <string.h>
#include <vector>
#include <SPI.h>
struct SDStub {
  std::vector<uint8_t> img; bool present = true, up = false; long writes = 0;
  bool begin(int, SPIClass&, uint32_t) { up = present; return up; }
  void end() { up = false; }
  size_t numSectors() { return up ? img.size() / 512 : 0; }
  bool readRAW(uint8_t* b, uint32_t s) { if (!up || (size_t)(s + 1) * 512 > img.size()) return false; memcpy(b, &img[(size_t)s * 512], 512); return true; }
  bool writeRAW(uint8_t* b, uint32_t s) { if (!up || (size_t)(s + 1) * 512 > img.size()) return false; writes++; memcpy(&img[(size_t)s * 512], b, 512); return true; }
  bool exists(const char*) { return false; }
};
extern SDStub SD;
