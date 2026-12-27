#pragma once
// ═══════════════════════════════════════════════════════════════════════════════
//  sd_manager.h — on-board microSD, its own dedicated SPI bus
// ═══════════════════════════════════════════════════════════════════════════════
// The TF slot is wired in SPI mode on GPIO1 (MOSI/CMD), GPIO2 (SCK), GPIO3 (MISO/D0)
// and GPIO17 (CS/D3) — separate from the display's QSPI bus (SPI2_HOST) — so card
// I/O (HSPI = SPI3) never contends with screen redraws.
#include <Arduino.h>
#include <SPI.h>

class SdManager {
public:
  bool begin();
  bool isOK() const { return _ok; }          // the VAULT partition; the media partition is os_media_mounted()

private:
  bool _beginVault();
  void _mountMedia();
  SPIClass _spi{HSPI};
  bool _ok = false;
};
