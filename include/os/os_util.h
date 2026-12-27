#pragma once
// Portable primitives: CRC-32 (zlib), SHA-256, HMAC, PBKDF2, constant-time compare.
// Pure C++, no platform calls — host-tested against the RFC / zlib vectors.
#include <stdint.h>
#include <stddef.h>

uint32_t os_crc32(const void* data, size_t n, uint32_t crc = 0);   // zlib poly 0xEDB88320; chainable: crc = os_crc32(b, n, crc)

struct OsSha256 {
  uint32_t h[8];
  uint8_t  buf[64];
  uint64_t total;
  size_t   fill;
};
void os_sha256_init(OsSha256* c);
void os_sha256_update(OsSha256* c, const void* d, size_t n);
void os_sha256_final(OsSha256* c, uint8_t out[32]);
void os_sha256(const void* d, size_t n, uint8_t out[32]);
void os_hmac_sha256(const uint8_t* key, size_t klen, const uint8_t* msg, size_t mlen, uint8_t out[32]);
// PBKDF2-HMAC-SHA256, derives `outLen` bytes (<= 32 is all we use).
void os_pbkdf2_sha256(const uint8_t* pw, size_t pwLen, const uint8_t* salt, size_t saltLen,
                      uint32_t iters, uint8_t* out, size_t outLen);
bool os_ct_equal(const uint8_t* a, const uint8_t* b, size_t n);     // constant-time
void os_secure_zero(void* p, size_t n);                             // not optimised away

#include <string.h>
// strlcpy semantics: always NUL-terminates, returns false if the source was truncated.
inline bool os_strlcpy(char* dst, size_t cap, const char* src) {
  if (!cap) return false;
  size_t n = src ? strlen(src) : 0;
  size_t c = n < cap - 1 ? n : cap - 1;
  if (c) memcpy(dst, src, c);
  dst[c] = 0;
  return n == c;
}
