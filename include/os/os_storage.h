#pragma once
// ═══════════════════════════════════════════════════════════════════════════════
//  os_storage.h — namespaced persistent storage over POSIX files.
//  Device: LittleFS is mounted at /littlefs (esp_littlefs VFS) so stdio works unchanged.
//  Host:   a temp directory. Same code, same tests.
//
//  os_fs_write_atomic(): write temp file -> flush -> rename over the target. A power cut leaves either
//  the complete old file or the complete new file, never a torn one (protocol hard rule 9).
// ═══════════════════════════════════════════════════════════════════════════════
#include <stddef.h>
#include <stdint.h>

void        os_fs_set_root(const char* root);     // default "/littlefs"
void        os_fs_set_sd_root(const char* root);  // default "/sd"; paths starting with "@sd/" live on the SD card
void        os_fs_set_media_root(const char* root); // default "/mp3"; paths starting with "@mp3/" (see os_media.h)
const char* os_fs_root();
bool os_fs_path(char* out, size_t cap, const char* rel);              // root + "/" + rel (rejects ".." and over-long paths)
bool os_fs_mkdirs(const char* relDir);                                // mkdir -p under root
bool os_fs_write_atomic(const char* rel, const void* data, size_t n);
bool os_fs_append(const char* rel, const void* data, size_t n);
int  os_fs_read(const char* rel, void* buf, size_t cap);              // bytes read, -1 if missing/unreadable
long os_fs_size(const char* rel);                                     // -1 if missing
bool os_fs_exists(const char* rel);
bool os_fs_remove(const char* rel);

// Tiny key/value store: one atomic file per key at kv/<ns>/<key>. Values <= 1 KB.
bool os_kv_set(const char* ns, const char* key, const void* v, size_t n);
int  os_kv_get(const char* ns, const char* key, void* buf, size_t cap);   // bytes, -1 if missing
bool os_kv_set_u32(const char* ns, const char* key, uint32_t v);
uint32_t os_kv_get_u32(const char* ns, const char* key, uint32_t dflt);
bool os_kv_del(const char* ns, const char* key);

// "Flip to wake" preference (Settings > Display, default on). The motion/power code checks it before acting on a raise.
bool os_flip_wake_enabled();
bool os_set_flip_wake_enabled(bool on);
