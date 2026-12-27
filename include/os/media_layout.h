#pragma once
// media_layout.h - pure parsing of the MBR and of the second partition's boot sector (host-testable).
#include <stdint.h>
#include <string.h>

struct MediaPart { uint32_t start, count; };
enum class MediaFs { Fat32, Fat16, ExFat, Other };

inline uint32_t media_le32(const uint8_t* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24); }
inline uint16_t media_le16(const uint8_t* p) { return (uint16_t)(p[0] | (p[1] << 8)); }

// The media partition is a primary MBR entry lying entirely AFTER the vault partition. The one that starts
// right where the vault ends wins; otherwise the lowest one. cardSectors == 0: card size unknown.
inline bool media_find_partition(const uint8_t* mbr, uint32_t vaultStart, uint32_t vaultCount, uint32_t cardSectors, MediaPart* out) {
  if (mbr[510] != 0x55 || mbr[511] != 0xAA) return false;
  const uint32_t vaultEnd = vaultStart + vaultCount;
  bool found = false;
  for (int i = 0; i < 4; i++) {
    const uint8_t* e = mbr + 446 + i * 16;
    uint8_t type = e[4];
    uint32_t start = media_le32(e + 8), count = media_le32(e + 12);
    if (type == 0 || type == 0x05 || type == 0x0F || type == 0xEE || count == 0) continue;   // empty / extended / GPT
    if (start < vaultEnd || (uint64_t)start + count > 0xFFFFFFFFull) continue;
    if (cardSectors && (uint64_t)start + count > cardSectors) continue;
    if (!found || start < out->start) { out->start = start; out->count = count; found = true; }
  }
  return found;
}

// A volume larger than its partition is refused: writing to it would leave the partition.
inline MediaFs media_check_boot(const uint8_t* b, uint32_t partCount) {
  if (b[510] != 0x55 || b[511] != 0xAA) return MediaFs::Other;
  if (!memcmp(b + 3, "EXFAT   ", 8)) return MediaFs::ExFat;
  uint32_t total = media_le32(b + 32);
  if (media_le16(b + 11) != 512) return MediaFs::Other;
  if (media_le16(b + 22) != 0) {                                  // FAT16 (partition types 0x06 / 0x0E)
    if (media_le16(b + 19)) total = media_le16(b + 19);
    if (memcmp(b + 54, "FAT16   ", 8) || media_le16(b + 17) == 0 || total == 0 || total > partCount) return MediaFs::Other;
    return MediaFs::Fat16;
  }
  if (media_le32(b + 36) == 0) return MediaFs::Other;
  if (memcmp(b + 82, "FAT32   ", 8) || total == 0 || total > partCount) return MediaFs::Other;
  return MediaFs::Fat32;
}
