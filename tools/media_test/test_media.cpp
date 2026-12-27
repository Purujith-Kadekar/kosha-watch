// The real src/sd_manager.cpp + ESP-IDF's FatFs on a RAM card laid out like the owner's:
// vault at sector 128 (20480 sectors), MP3 partition from sector 20608.
#include "sd_manager.h"
#include "os/os_media.h"
#include <SD.h>
#include <ff.h>
#include <diskio_impl.h>
#include <esp_vfs_fat.h>
#include <stdlib.h>
#include <string>

SDStub SD;
static ff_diskio_impl_t s_drv[2];
static FATFS s_vfsFs[2];
void ff_diskio_register(BYTE p, const ff_diskio_impl_t* i) { if (i) s_drv[p] = *i; else memset(&s_drv[p], 0, sizeof s_drv[p]); }
esp_err_t ff_diskio_get_drive(BYTE* o) { for (BYTE i = 0; i < 2; i++) if (!s_drv[i].read) { *o = i; return ESP_OK; } return 1; }
esp_err_t esp_vfs_fat_register(const char* base, const char* d, size_t, FATFS** out) {
  if (!strcmp(base, "/sd")) return ESP_ERR_INVALID_STATE;      // SD.begin() already did it
  *out = &s_vfsFs[d[0] - '0']; return ESP_OK;
}
extern "C" {
DSTATUS disk_initialize(BYTE p) { return s_drv[p].init ? s_drv[p].init(p) : STA_NOINIT; }
DSTATUS disk_status(BYTE p) { return s_drv[p].status ? s_drv[p].status(p) : STA_NOINIT; }
DRESULT disk_read(BYTE p, BYTE* b, LBA_t s, UINT n) { return s_drv[p].read ? s_drv[p].read(p, b, s, n) : RES_NOTRDY; }
DRESULT disk_write(BYTE p, const BYTE* b, LBA_t s, UINT n) { return s_drv[p].write ? s_drv[p].write(p, b, s, n) : RES_NOTRDY; }
DRESULT disk_ioctl(BYTE p, BYTE c, void* b) { return s_drv[p].ioctl ? s_drv[p].ioctl(p, c, b) : RES_NOTRDY; }
DWORD get_fattime() { return 0; }
void* ff_memalloc(UINT n) { return malloc(n); }
void ff_memfree(void* p) { free(p); }
}

// ── test-only formatting of a partition of the RAM card ──
static uint32_t F_off, F_cnt;
static DSTATUS f_st(BYTE) { return 0; }
static DRESULT f_rd(BYTE, BYTE* b, DWORD s, UINT n) { memcpy(b, &SD.img[(size_t)(F_off + s) * 512], n * 512); return RES_OK; }
static DRESULT f_wr(BYTE, const BYTE* b, DWORD s, UINT n) { memcpy(&SD.img[(size_t)(F_off + s) * 512], b, n * 512); return RES_OK; }
static DRESULT f_io(BYTE, BYTE c, void* b) { if (c == GET_SECTOR_COUNT) *(DWORD*)b = F_cnt; if (c == GET_SECTOR_SIZE) *(WORD*)b = 512; if (c == GET_BLOCK_SIZE) *(DWORD*)b = 1; return RES_OK; }
static void format(uint32_t off, uint32_t cnt, BYTE fmt) {
  F_off = off; F_cnt = cnt; ff_diskio_impl_t i{f_st, f_st, f_rd, f_wr, f_io}; ff_diskio_register(0, &i);
  static BYTE work[4096]; MKFS_PARM p{(BYTE)(fmt | FM_SFD), 1, 0, 0, 512};
  FRESULT r = f_mkfs("0:", &p, work, sizeof work); if (r) { printf("mkfs %d\n", r); exit(2); }
  ff_diskio_register(0, nullptr);
}
static const uint32_t VS = 128, VC = 20480, MS = 20608, MC = 81920, TOTAL = MS + MC + 64;
static void entry(int i, uint8_t type, uint32_t start, uint32_t count) {
  uint8_t* e = &SD.img[446 + i * 16]; e[4] = type; memcpy(e + 8, &start, 4); memcpy(e + 12, &count, 4);
  SD.img[510] = 0x55; SD.img[511] = 0xAA;
}
static void card() {
  SD.img.assign((size_t)TOTAL * 512, 0);
  format(VS, VC, FM_FAT); format(MS, MC, FM_FAT32);
  entry(0, 0x0C, MS, MC); entry(1, 0x0E, VS, VC);            // media listed FIRST: order must not matter
}
static int g_pass, g_fail;
#define CHECK(c) do { if (c) g_pass++; else { g_fail++; printf("  FAIL line %d: %s\n", __LINE__, #c); } } while (0)
static bool put(const char* path, const std::string& s) {
  FIL f; UINT n = 0; if (f_open(&f, path, FA_WRITE | FA_CREATE_ALWAYS)) return false;
  bool ok = !f_write(&f, s.data(), s.size(), &n) && n == s.size(); return f_close(&f) == FR_OK && ok;
}
static std::string get(const char* path) { FIL f; char b[9000]; UINT n = 0; if (f_open(&f, path, FA_READ)) return "?"; f_read(&f, b, sizeof b, &n); f_close(&f); return std::string(b, n); }
// true if every changed sector lies in [from, from + count)
static bool only_changed(const std::vector<uint8_t>& before, uint32_t from, uint32_t count) {
  for (uint32_t s = 0; s < TOTAL; s++)
    if ((s < from || s >= from + count) && memcmp(&before[(size_t)s * 512], &SD.img[(size_t)s * 512], 512)) { printf("  changed sector %u\n", s); return false; }
  return true;
}

int main() {
  static SdManager sd;
  card();
  CHECK(sd.begin() && os_media_mounted() && s_drv[1].read);

  std::string big(8000, 'm');
  std::vector<uint8_t> snap = SD.img;
  CHECK(!f_mkdir("1:/VNOTES") && put("1:/VNOTES/2026-12-25_14-30-05.mp3", big) && get("1:/VNOTES/2026-12-25_14-30-05.mp3") == big);
  CHECK(only_changed(snap, MS, MC));                              // media writes never leave its partition
  snap = SD.img;
  CHECK(put("0:/vault.db", "v1") && !f_rename("0:/vault.db", "0:/vault.db.bak") && put("0:/vault.db", "v2"));
  CHECK(only_changed(snap, VS, VC));
  BYTE sec[512] = {0};
  CHECK(s_drv[1].write(1, sec, MC, 1) == RES_PARERR && s_drv[1].write(1, sec, MC - 1, 2) == RES_PARERR);

  // a remount (vault save-time recovery) keeps an open media file usable
  FIL f; UINT n;
  CHECK(!f_open(&f, "1:/open.bin", FA_WRITE | FA_CREATE_ALWAYS) && !f_write(&f, "ab", 2, &n));
  CHECK(sd.begin() && os_media_mounted() && !f_write(&f, "cd", 2, &n) && !f_close(&f) && get("1:/open.bin") == "abcd");

  // failures: media stays unmounted, the vault still mounts, nothing on the media side is written
  auto bad = [&](const char* what, void (*damage)()) {
    card(); damage(); std::vector<uint8_t> before = SD.img;
    printf("-- %s\n", what);
    CHECK(sd.begin() && !os_media_mounted());
    CHECK(put("0:/vault.db", "x") && get("0:/vault.db") == "x" && only_changed(before, VS, VC));
    CHECK(!put("1:/x.bin", "x"));
  };
  bad("exFAT", [] { memcpy(&SD.img[(size_t)MS * 512 + 3], "EXFAT   ", 8); });
  bad("unformatted", [] { memset(&SD.img[(size_t)MS * 512], 0, 512); });
  bad("no second partition", [] { entry(0, 0, 0, 0); });
  bad("volume larger than its partition", [] { entry(0, 0x0C, MS, MC - 100); });
  bad("partition overlaps the vault", [] { entry(0, 0x0C, VS + 10, MC); });
  card(); CHECK(sd.begin() && os_media_mounted());                 // and it comes back with a good card

  SD.present = false; CHECK(!sd.begin() && !os_media_mounted()); SD.present = true;
  printf("media: %d passed, %d failed\n", g_pass, g_fail);
  return g_fail ? 1 : 0;
}
