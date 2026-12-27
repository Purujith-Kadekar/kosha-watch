#include "os/game2048.h"
#include <string.h>
uint32_t Game2048::rnd() { _s ^= _s << 13; _s ^= _s >> 17; _s ^= _s << 5; return _s; }   // xorshift32
void Game2048::spawn() {
  int e[16], n = 0;
  for (int i = 0; i < 16; i++) if (!_b[i / 4][i % 4]) e[n++] = i;
  if (!n) return;
  int k = e[rnd() % n]; _b[k / 4][k % 4] = (rnd() % 10 == 0) ? 2 : 1;
}
void Game2048::reset(uint32_t seed) { memset(_b, 0, sizeof _b); _score = 0; _won = false; _s = seed ? seed : 1; spawn(); spawn(); }
bool Game2048::move(G2Dir d) {
  bool changed = false;
  for (int line = 0; line < 4; line++) {
    uint8_t v[4]; int n = 0;
    for (int i = 0; i < 4; i++) {                                    // read the line in movement order
      int r = d == G2Dir::Left || d == G2Dir::Right ? line : (d == G2Dir::Up ? i : 3 - i);
      int c = d == G2Dir::Up || d == G2Dir::Down ? line : (d == G2Dir::Left ? i : 3 - i);
      if (_b[r][c]) v[n++] = _b[r][c];
    }
    uint8_t o[4] = {0, 0, 0, 0}; int m = 0;
    for (int i = 0; i < n; i++) {
      if (i + 1 < n && v[i] == v[i + 1]) { o[m++] = v[i] + 1; _score += 1u << (v[i] + 1); if (v[i] + 1 >= 11) _won = true; i++; }
      else o[m++] = v[i];
    }
    for (int i = 0; i < 4; i++) {
      int r = d == G2Dir::Left || d == G2Dir::Right ? line : (d == G2Dir::Up ? i : 3 - i);
      int c = d == G2Dir::Up || d == G2Dir::Down ? line : (d == G2Dir::Left ? i : 3 - i);
      if (_b[r][c] != o[i]) { changed = true; _b[r][c] = o[i]; }
    }
  }
  if (changed) { spawn(); if (_score > _best) _best = _score; }
  return changed;
}
bool Game2048::over() const {
  for (int r = 0; r < 4; r++) for (int c = 0; c < 4; c++) {
    if (!_b[r][c]) return false;
    if (c < 3 && _b[r][c] == _b[r][c + 1]) return false;
    if (r < 3 && _b[r][c] == _b[r + 1][c]) return false;
  }
  return true;
}
int Game2048::maxExp() const { int m = 0; for (int r = 0; r < 4; r++) for (int c = 0; c < 4; c++) if (_b[r][c] > m) m = _b[r][c]; return m; }
