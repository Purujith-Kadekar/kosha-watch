#include "os/os_util.h"
#include <string.h>

// ── CRC-32 (zlib / IEEE 802.3, reflected, poly 0xEDB88320) ───────────────────
static uint32_t s_crcTab[256];
static bool s_crcInit = false;
static void crc_init() {
  for (uint32_t i = 0; i < 256; i++) {
    uint32_t c = i;
    for (int k = 0; k < 8; k++) c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
    s_crcTab[i] = c;
  }
  s_crcInit = true;
}
uint32_t os_crc32(const void* data, size_t n, uint32_t crc) {
  if (!s_crcInit) crc_init();               // benign race: the table is deterministic
  const uint8_t* p = (const uint8_t*)data;
  crc = ~crc;
  while (n--) crc = s_crcTab[(crc ^ *p++) & 0xFF] ^ (crc >> 8);
  return ~crc;
}

// ── SHA-256 ──────────────────────────────────────────────────────────────────
static const uint32_t K[64] = {
  0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
  0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
  0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
  0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
  0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
  0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
  0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
  0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2};
#define ROR(x, n) (((x) >> (n)) | ((x) << (32 - (n))))

static void sha_block(OsSha256* c, const uint8_t* p) {
  uint32_t w[64];
  for (int i = 0; i < 16; i++)
    w[i] = ((uint32_t)p[i*4] << 24) | ((uint32_t)p[i*4+1] << 16) | ((uint32_t)p[i*4+2] << 8) | p[i*4+3];
  for (int i = 16; i < 64; i++) {
    uint32_t s0 = ROR(w[i-15], 7) ^ ROR(w[i-15], 18) ^ (w[i-15] >> 3);
    uint32_t s1 = ROR(w[i-2], 17) ^ ROR(w[i-2], 19) ^ (w[i-2] >> 10);
    w[i] = w[i-16] + s0 + w[i-7] + s1;
  }
  uint32_t a=c->h[0],b=c->h[1],cc=c->h[2],d=c->h[3],e=c->h[4],f=c->h[5],g=c->h[6],h=c->h[7];
  for (int i = 0; i < 64; i++) {
    uint32_t S1 = ROR(e, 6) ^ ROR(e, 11) ^ ROR(e, 25);
    uint32_t ch = (e & f) ^ (~e & g);
    uint32_t t1 = h + S1 + ch + K[i] + w[i];
    uint32_t S0 = ROR(a, 2) ^ ROR(a, 13) ^ ROR(a, 22);
    uint32_t mj = (a & b) ^ (a & cc) ^ (b & cc);
    uint32_t t2 = S0 + mj;
    h=g; g=f; f=e; e=d+t1; d=cc; cc=b; b=a; a=t1+t2;
  }
  c->h[0]+=a; c->h[1]+=b; c->h[2]+=cc; c->h[3]+=d; c->h[4]+=e; c->h[5]+=f; c->h[6]+=g; c->h[7]+=h;
}
void os_sha256_init(OsSha256* c) {
  static const uint32_t iv[8] = {0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19};
  memcpy(c->h, iv, sizeof iv); c->total = 0; c->fill = 0;
}
void os_sha256_update(OsSha256* c, const void* d, size_t n) {
  const uint8_t* p = (const uint8_t*)d;
  c->total += n;
  while (n) {
    size_t t = 64 - c->fill; if (t > n) t = n;
    memcpy(c->buf + c->fill, p, t); c->fill += t; p += t; n -= t;
    if (c->fill == 64) { sha_block(c, c->buf); c->fill = 0; }
  }
}
void os_sha256_final(OsSha256* c, uint8_t out[32]) {
  uint64_t bits = c->total * 8;
  uint8_t pad = 0x80; os_sha256_update(c, &pad, 1);
  uint8_t z = 0; while (c->fill != 56) os_sha256_update(c, &z, 1);
  uint8_t L[8]; for (int i = 0; i < 8; i++) L[i] = (uint8_t)(bits >> (56 - 8*i));
  os_sha256_update(c, L, 8);
  for (int i = 0; i < 8; i++) { out[i*4]=c->h[i]>>24; out[i*4+1]=c->h[i]>>16; out[i*4+2]=c->h[i]>>8; out[i*4+3]=c->h[i]; }
}
void os_sha256(const void* d, size_t n, uint8_t out[32]) {
  OsSha256 c; os_sha256_init(&c); os_sha256_update(&c, d, n); os_sha256_final(&c, out);
}
void os_hmac_sha256(const uint8_t* key, size_t klen, const uint8_t* msg, size_t mlen, uint8_t out[32]) {
  uint8_t k[64] = {0};
  if (klen > 64) os_sha256(key, klen, k); else memcpy(k, key, klen);
  uint8_t ip[64], op[64];
  for (int i = 0; i < 64; i++) { ip[i] = k[i] ^ 0x36; op[i] = k[i] ^ 0x5c; }
  uint8_t inner[32]; OsSha256 c;
  os_sha256_init(&c); os_sha256_update(&c, ip, 64); os_sha256_update(&c, msg, mlen); os_sha256_final(&c, inner);
  os_sha256_init(&c); os_sha256_update(&c, op, 64); os_sha256_update(&c, inner, 32); os_sha256_final(&c, out);
}
void os_pbkdf2_sha256(const uint8_t* pw, size_t pwLen, const uint8_t* salt, size_t saltLen,
                      uint32_t iters, uint8_t* out, size_t outLen) {
  // Precompute the HMAC pads once: the inner loop is 2 compressions per round instead of 4.
  uint8_t k[64] = {0};
  if (pwLen > 64) os_sha256(pw, pwLen, k); else memcpy(k, pw, pwLen);
  uint8_t ip[64], op[64];
  for (int i = 0; i < 64; i++) { ip[i] = k[i] ^ 0x36; op[i] = k[i] ^ 0x5c; }
  OsSha256 ictx, octx;
  os_sha256_init(&ictx); os_sha256_update(&ictx, ip, 64);
  os_sha256_init(&octx); os_sha256_update(&octx, op, 64);
  for (uint32_t blk = 1; outLen; blk++) {
    uint8_t be[4] = {(uint8_t)(blk >> 24), (uint8_t)(blk >> 16), (uint8_t)(blk >> 8), (uint8_t)blk};
    uint8_t u[32], t[32];
    OsSha256 c = ictx; os_sha256_update(&c, salt, saltLen); os_sha256_update(&c, be, 4); os_sha256_final(&c, u);
    c = octx; os_sha256_update(&c, u, 32); os_sha256_final(&c, u);
    memcpy(t, u, 32);
    for (uint32_t i = 1; i < iters; i++) {
      c = ictx; os_sha256_update(&c, u, 32); os_sha256_final(&c, u);
      c = octx; os_sha256_update(&c, u, 32); os_sha256_final(&c, u);
      for (int j = 0; j < 32; j++) t[j] ^= u[j];
    }
    size_t take = outLen < 32 ? outLen : 32;
    memcpy(out, t, take); out += take; outLen -= take;
  }
  os_secure_zero(k, sizeof k); os_secure_zero(ip, sizeof ip); os_secure_zero(op, sizeof op);
}
bool os_ct_equal(const uint8_t* a, const uint8_t* b, size_t n) {
  uint8_t d = 0; for (size_t i = 0; i < n; i++) d |= a[i] ^ b[i]; return d == 0;
}
void os_secure_zero(void* p, size_t n) { volatile uint8_t* v = (volatile uint8_t*)p; while (n--) *v++ = 0; }
