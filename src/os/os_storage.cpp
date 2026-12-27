#include "os/os_storage.h"
#include "os/os_media.h"
#include "os/os_port.h"
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <errno.h>
#include <initializer_list>
#include <atomic>

static char s_root[96] = "/littlefs";
static char s_sd[96] = "/sd";
static char s_mp3[96] = OS_MEDIA_ROOT;
void os_fs_set_media_root(const char* r) { strncpy(s_mp3, r, sizeof s_mp3 - 1); s_mp3[sizeof s_mp3 - 1] = 0; }
void os_fs_set_root(const char* r) { strncpy(s_root, r, sizeof s_root - 1); s_root[sizeof s_root - 1] = 0; }
void os_fs_set_sd_root(const char* r) { strncpy(s_sd, r, sizeof s_sd - 1); s_sd[sizeof s_sd - 1] = 0; }
const char* os_fs_root() { return s_root; }

// "@sd/..." addresses the SD card vault partition, "@mp3/..." the media partition, everything else the internal LittleFS volume.
static bool resolve(const char* rel, char* out, size_t cap, size_t* rootLen) {
  if (!rel || strstr(rel, "..")) return false;
  const char* root = s_root;
  if (!strncmp(rel, "@sd/", 4)) { root = s_sd; rel += 4; }
  else if (!strncmp(rel, "@mp3/", 5)) { root = s_mp3; rel += 5; }
  while (*rel == '/') rel++;
  int n = snprintf(out, cap, "%s/%s", root, rel);
  if (rootLen) *rootLen = strlen(root);
  return n > 0 && (size_t)n < cap;
}
bool os_fs_path(char* out, size_t cap, const char* rel) { return resolve(rel, out, cap, nullptr); }
bool os_fs_mkdirs(const char* relDir) {
  char p[160]; size_t rl = 0; if (!resolve(relDir, p, sizeof p, &rl)) return false;
  for (char* c = p + rl + 1; *c; c++) {
    if (*c == '/') { *c = 0; mkdir(p, 0755); *c = '/'; }
  }
  if (mkdir(p, 0755) != 0 && errno != EEXIST) return false;
  return true;
}
static void ensure_parent(const char* rel) {
  char d[160]; strncpy(d, rel, sizeof d - 1); d[sizeof d - 1] = 0;
  char* s = strrchr(d, '/'); if (s) { *s = 0; os_fs_mkdirs(d); }
}
bool os_fs_write_atomic(const char* rel, const void* data, size_t n) {
  char p[160], t[170];
  if (!os_fs_path(p, sizeof p, rel)) return false;
  static OsMutex* wm = os_mutex_new();     // UI and loop tasks both write; two writers of one file would share its .tmp
  OsLock lock(wm);
  ensure_parent(rel);
  snprintf(t, sizeof t, "%s.tmp", p);
  FILE* f = fopen(t, "wb"); if (!f) return false;
  bool ok = (n == 0) || fwrite(data, 1, n, f) == n;
  ok = (fflush(f) == 0) && ok;
  ok = (fclose(f) == 0) && ok;
  if (!ok) { remove(t); return false; }
  if (rename(t, p) != 0) {                 // FAT (SD) refuses to overwrite: remove then rename
    if (errno != EEXIST) { remove(t); return false; }   // any other failure keeps the old file
    remove(p);
    if (rename(t, p) != 0) { remove(t); return false; }
  }
  return true;
}
bool os_fs_append(const char* rel, const void* data, size_t n) {
  char p[160]; if (!os_fs_path(p, sizeof p, rel)) return false;
  ensure_parent(rel);
  FILE* f = fopen(p, "ab"); if (!f) return false;
  bool ok = fwrite(data, 1, n, f) == n;
  ok = (fclose(f) == 0) && ok;
  return ok;
}
int os_fs_read(const char* rel, void* buf, size_t cap) {
  char p[160]; if (!os_fs_path(p, sizeof p, rel)) return -1;
  FILE* f = fopen(p, "rb"); if (!f) return -1;
  size_t n = fread(buf, 1, cap, f);
  bool err = ferror(f) != 0;
  fclose(f);
  return err ? -1 : (int)n;
}
long os_fs_size(const char* rel) {
  char p[160]; if (!os_fs_path(p, sizeof p, rel)) return -1;
  struct stat st; if (stat(p, &st) != 0) return -1;
  return (long)st.st_size;
}
bool os_fs_exists(const char* rel) { return os_fs_size(rel) >= 0; }
bool os_fs_remove(const char* rel) {
  char p[160]; if (!os_fs_path(p, sizeof p, rel)) return false;
  return remove(p) == 0;
}

static bool kv_path(char* out, size_t cap, const char* ns, const char* key) {
  for (const char* s : {ns, key})
    for (const char* c = s; *c; c++)
      if (!((*c >= 'a' && *c <= 'z') || (*c >= 'A' && *c <= 'Z') || (*c >= '0' && *c <= '9') || *c == '_' || *c == '-')) return false;
  int n = snprintf(out, cap, "kv/%s/%s", ns, key);
  return n > 0 && (size_t)n < cap;
}
bool os_kv_set(const char* ns, const char* key, const void* v, size_t n) {
  char p[96]; if (n > 1024 || !kv_path(p, sizeof p, ns, key)) return false;
  return os_fs_write_atomic(p, v, n);
}
int os_kv_get(const char* ns, const char* key, void* buf, size_t cap) {
  char p[96]; if (!kv_path(p, sizeof p, ns, key)) return -1;
  return os_fs_read(p, buf, cap);
}
bool os_kv_set_u32(const char* ns, const char* key, uint32_t v) { return os_kv_set(ns, key, &v, 4); }
uint32_t os_kv_get_u32(const char* ns, const char* key, uint32_t d) {
  uint32_t v; return os_kv_get(ns, key, &v, 4) == 4 ? v : d;
}
bool os_kv_del(const char* ns, const char* key) {
  char p[96]; if (!kv_path(p, sizeof p, ns, key)) return false; return os_fs_remove(p);
}

static std::atomic<int8_t> s_flip{-1};     // -1 = not read yet (callers may poll this every few ms)
bool os_flip_wake_enabled() {
  int8_t v = s_flip.load();
  if (v < 0) { v = os_kv_get_u32("os", "flipwake", 1) ? 1 : 0; s_flip.store(v); }
  return v == 1;
}
bool os_set_flip_wake_enabled(bool on) {
  if (!os_kv_set_u32("os", "flipwake", on ? 1 : 0)) return false;
  s_flip.store(on ? 1 : 0);
  return true;
}
