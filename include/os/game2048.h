#pragma once
// game2048.h — pure 2048 rules (no UI): deterministic given the RNG, fully host-tested.
#include <stdint.h>
enum class G2Dir : uint8_t { Left, Right, Up, Down };
class Game2048 {
public:
  void reset(uint32_t seed);
  bool move(G2Dir d);                          // true if the board changed (a tile is spawned only then)
  uint8_t cell(int r, int c) const { return _b[r][c]; }   // exponent: 0 = empty, 1 = 2, 2 = 4 ...
  uint32_t value(int r, int c) const { return _b[r][c] ? (1u << _b[r][c]) : 0; }
  uint32_t score() const { return _score; }
  uint32_t best() const { return _best; }
  void setBest(uint32_t b) { _best = b; }
  bool won() const { return _won; }
  bool over() const;                           // no empty cell and no merge available
  int  maxExp() const;
  // state save/restore (the app persists an unfinished game) — also what the tests use to build positions
  void clear() { for (int r = 0; r < 4; r++) for (int c = 0; c < 4; c++) _b[r][c] = 0; _score = 0; _won = false; }
  bool setCell(int r, int c, uint8_t exp) { if (r < 0 || r > 3 || c < 0 || c > 3 || exp > 16) return false; _b[r][c] = exp; return true; }
  void setScore(uint32_t s) { _score = s; }
private:
  uint32_t rnd(); void spawn();
  uint8_t _b[4][4]; uint32_t _score = 0, _best = 0, _s = 1; bool _won = false;
};
