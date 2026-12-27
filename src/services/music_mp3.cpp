// MP3 frame header, ID3v1/ID3v2 and Xing/Info/VBRI parsing for the music player. Portable; every size read from a file
// is bounds-checked, because SD content is untrusted.
#include "os/music_player.h"
#include <string.h>
#include <strings.h>

static uint32_t be32(const uint8_t* p) { return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3]; }
static uint32_t syncsafe(const uint8_t* p) { return ((uint32_t)(p[0] & 0x7F) << 21) | ((uint32_t)(p[1] & 0x7F) << 14) | ((uint32_t)(p[2] & 0x7F) << 7) | (p[3] & 0x7F); }

bool mp3_parse_header(const uint8_t* p, Mp3Header& h) {
  if (p[0] != 0xFF || (p[1] & 0xE0) != 0xE0) return false;
  int ver = (p[1] >> 3) & 3, layer = (p[1] >> 1) & 3, br = p[2] >> 4, sr = (p[2] >> 2) & 3, pad = (p[2] >> 1) & 1;
  if (ver == 1 || layer != 1 || br == 0 || br == 15 || sr == 3) return false;
  static const int K1[15] = {0,32,40,48,56,64,80,96,112,128,160,192,224,256,320};
  static const int K2[15] = {0,8,16,24,32,40,48,56,64,80,96,112,128,144,160};
  static const int R[3] = {44100, 48000, 32000};
  bool m1 = ver == 3;
  h.version = m1 ? 1 : (ver == 2 ? 2 : 25);
  h.rate = R[sr] >> (m1 ? 0 : (ver == 2 ? 1 : 2));
  h.kbps = m1 ? K1[br] : K2[br];
  h.channels = (p[3] >> 6) == 3 ? 1 : 2;
  h.samples = m1 ? 1152 : 576;
  h.bytes = (m1 ? 144000 : 72000) * h.kbps / h.rate + pad;
  return h.bytes > 4;
}

bool mp3_is_mp3_name(const char* n) {
  size_t l = strlen(n);
  return l > 4 && n[0] != '.' && !strcasecmp(n + l - 4, ".mp3");     // ".": macOS "._x.mp3" metadata files
}
void mp3_title_from_name(const char* n, char* out, size_t cap) {
  if (!cap) return;
  size_t l = strlen(n);
  if (mp3_is_mp3_name(n)) l -= 4;
  if (l >= cap) { l = cap - 1; while (l && ((uint8_t)n[l] & 0xC0) == 0x80) l--; }   // never cut a UTF-8 character
  memcpy(out, n, l); out[l] = 0;
}

namespace {
bool put_utf8(char* out, size_t cap, size_t& n, uint32_t c) {
  uint8_t b[4]; int k;
  if (c < 0x80) { b[0] = c; k = 1; }
  else if (c < 0x800) { b[0] = 0xC0 | (c >> 6); b[1] = 0x80 | (c & 63); k = 2; }
  else if (c < 0x10000) { b[0] = 0xE0 | (c >> 12); b[1] = 0x80 | ((c >> 6) & 63); b[2] = 0x80 | (c & 63); k = 3; }
  else { b[0] = 0xF0 | (c >> 18); b[1] = 0x80 | ((c >> 12) & 63); b[2] = 0x80 | ((c >> 6) & 63); b[3] = 0x80 | (c & 63); k = 4; }
  if (n + k + 1 > cap) return false;
  memcpy(out + n, b, k); n += k; return true;
}
// enc: 0 Latin-1, 1 UTF-16 with BOM, 2 UTF-16BE, 3 UTF-8
void text_to_utf8(const uint8_t* s, size_t len, int enc, char* out, size_t cap) {
  size_t n = 0;
  if (enc == 1 || enc == 2) {
    bool be = enc == 2; size_t i = 0;
    if (len >= 2 && s[0] == 0xFF && s[1] == 0xFE) { be = false; i = 2; }
    else if (len >= 2 && s[0] == 0xFE && s[1] == 0xFF) { be = true; i = 2; }
    for (; i + 1 < len; i += 2) {
      uint32_t c = be ? (s[i] << 8 | s[i + 1]) : (s[i + 1] << 8 | s[i]);
      if (!c) break;
      if (c >= 0xD800 && c < 0xDC00 && i + 3 < len) {
        uint32_t d = be ? (s[i + 2] << 8 | s[i + 3]) : (s[i + 3] << 8 | s[i + 2]);
        if (d >= 0xDC00 && d < 0xE000) { c = 0x10000 + ((c - 0xD800) << 10) + (d - 0xDC00); i += 2; }
      }
      if (c >= 0xD800 && c < 0xE000) c = '?';
      if (!put_utf8(out, cap, n, c)) break;
    }
  } else if (enc == 3) {
    size_t l = 0; while (l < len && s[l]) l++;
    if (l >= cap) { l = cap - 1; while (l && (s[l] & 0xC0) == 0x80) l--; }
    memcpy(out, s, l); n = l;
  } else {
    for (size_t i = 0; i < len && s[i]; i++) if (!put_utf8(out, cap, n, s[i])) break;
  }
  while (n && out[n - 1] == ' ') n--;
  out[n] = 0;
}

bool read_at(FILE* f, uint32_t off, void* buf, size_t n) { return fseek(f, (long)off, SEEK_SET) == 0 && fread(buf, 1, n, f) == n; }

uint32_t parse_id3v2(FILE* f, uint32_t size, Mp3Meta& m) {       // returns the number of bytes to skip
  uint8_t h[10];
  if (size < 10 || !read_at(f, 0, h, 10) || memcmp(h, "ID3", 3) || h[3] < 2 || h[3] > 4) return 0;
  uint32_t body = syncsafe(h + 6), end = 10 + body, total = end + ((h[5] & 0x10) ? 10 : 0);
  if (total > size) return 0;
  int ver = h[3]; uint32_t off = 10;
  if ((h[5] & 0x40) && ver >= 3) {                               // extended header
    uint8_t e[4];
    if (!read_at(f, off, e, 4)) return total;
    uint32_t el = ver == 4 ? syncsafe(e) : be32(e) + 4;
    if (el > body) return total;
    off += el;
  }
  const uint32_t hl = ver == 2 ? 6 : 10;
  for (int guard = 0; guard < 128 && off + hl <= end && (!m.title[0] || !m.artist[0]); guard++) {
    uint8_t fh[10];
    if (!read_at(f, off, fh, hl) || !fh[0]) break;
    uint32_t fl = ver == 2 ? ((uint32_t)fh[3] << 16 | fh[4] << 8 | fh[5]) : ver == 4 ? syncsafe(fh + 4) : be32(fh + 4);
    if (fl > end - off - hl) break;
    char* dst = nullptr; size_t cap = 0;
    if (!memcmp(fh, ver == 2 ? "TT2" : "TIT2", ver == 2 ? 3 : 4)) { dst = m.title; cap = sizeof m.title; }
    else if (!memcmp(fh, ver == 2 ? "TP1" : "TPE1", ver == 2 ? 3 : 4)) { dst = m.artist; cap = sizeof m.artist; }
    if (dst && fl > 1) {
      uint8_t t[256];
      size_t n = fl < sizeof t ? fl : sizeof t;
      if (read_at(f, off + hl, t, n)) text_to_utf8(t + 1, n - 1, t[0], dst, cap);
    }
    off += hl + fl;
  }
  return total;
}
}  // namespace

bool mp3_read_meta(FILE* f, uint32_t fileSize, Mp3Meta& m) {
  m = Mp3Meta();
  uint32_t start = parse_id3v2(f, fileSize, m), end = fileSize;
  uint8_t v1[128];
  if (fileSize >= start + 128 && read_at(f, fileSize - 128, v1, 128) && !memcmp(v1, "TAG", 3)) {
    end -= 128;
    if (!m.title[0]) text_to_utf8(v1 + 3, 30, 0, m.title, sizeof m.title);
    if (!m.artist[0]) text_to_utf8(v1 + 33, 30, 0, m.artist, sizeof m.artist);
  }
  // first frame: two consistent headers in a row (a lone 0xFFEx in junk is not enough)
  uint8_t b[2048]; Mp3Header h{}; uint32_t first = 0; bool found = false;
  for (uint32_t base = start; base + 4 <= end && base < start + 64 * 1024 && !found; base += sizeof b - 3) {
    if (fseek(f, (long)base, SEEK_SET) != 0) return false;
    size_t n = fread(b, 1, sizeof b, f);
    if (n < 4) break;
    for (size_t i = 0; i + 4 <= n; i++) {
      if (!mp3_parse_header(b + i, h) || base + i + h.bytes > end) continue;
      uint8_t nx[4]; Mp3Header h2{};
      uint32_t at = base + (uint32_t)i + h.bytes;
      if (at + 4 <= end && !(read_at(f, at, nx, 4) && mp3_parse_header(nx, h2) && h2.rate == h.rate)) continue;
      first = base + (uint32_t)i; found = true; break;
    }
  }
  if (!found) return false;
  m.audioStart = first; m.audioBytes = end - first;

  // Xing / Info (inside the first frame) or VBRI
  uint32_t frames = 0;
  uint8_t x[192] = {0};
  uint32_t xoff = 4 + (h.version == 1 ? (h.channels == 1 ? 17 : 32) : (h.channels == 1 ? 9 : 17));
  if (fseek(f, (long)first, SEEK_SET) == 0) {
    size_t n = fread(x, 1, sizeof x, f);
    if (xoff + 8 <= n && (!memcmp(x + xoff, "Xing", 4) || !memcmp(x + xoff, "Info", 4))) {
      uint32_t flags = be32(x + xoff + 4), p = xoff + 8;
      if ((flags & 1) && p + 4 <= n) { frames = be32(x + p); p += 4; }
      if (flags & 2) p += 4;
      if ((flags & 4) && p + 100 <= n) { memcpy(m.toc, x + p, 100); m.hasToc = true; }
    } else if (36 + 18 <= n && !memcmp(x + 36, "VBRI", 4)) frames = be32(x + 36 + 14);
  }
  if (frames && frames < 10000000u) m.durationMs = (uint32_t)((uint64_t)frames * h.samples * 1000 / h.rate);
  else m.durationMs = (uint32_t)((uint64_t)m.audioBytes * 8 / h.kbps);       // constant bit rate estimate
  return true;
}
