#pragma once
// ble_policy.h — which connection is the board, and which one may receive keystrokes.
// No NimBLE / Arduino dependency, so the host tests compile the same code. NOT thread safe: the caller locks.
#include <stdint.h>
#include <string.h>
#include <ctype.h>

static const uint16_t BLE_NO_CONN = 0xFFFF;
static const int      BLE_PEER_SLOTS = 3;              // = CONFIG_BT_NIMBLE_MAX_CONNECTIONS

enum : uint8_t { BLE_SUB_HID = 1, BLE_SUB_ACK = 2, BLE_SUB_OPS = 4, BLE_SUB_VOICE = 8 };
static const uint8_t BLE_SUB_VENTUNO = BLE_SUB_ACK | BLE_SUB_OPS | BLE_SUB_VOICE;

class BlePeers {
public:
  void clear() { memset(_p, 0, sizeof(_p)); _board = BLE_NO_CONN; _order = 0; }
  BlePeers() { clear(); }

  void add(uint16_t h) {
    if (find(h)) return;
    for (auto& p : _p) if (!p.used) { p = Peer{}; p.used = true; p.h = h; p.order = ++_order; return; }
  }
  void remove(uint16_t h) {
    Peer* p = find(h);
    if (p) p->used = false;
    if (_board == h) {
      _board = BLE_NO_CONN;
      for (auto& q : _p) if (q.used && (q.subs & BLE_SUB_VENTUNO)) offerBoard(q.h);   // another subscriber takes over
    }
  }
  void setEncrypted(uint16_t h, bool e) {
    Peer* p = find(h);
    if (!p) return;
    p->enc = e;
    if (e && (p->subs & BLE_SUB_VENTUNO)) offerBoard(h);
  }
  void setSub(uint16_t h, uint8_t bit, bool on) {
    Peer* p = find(h);
    if (!p) return;
    if (on) p->subs |= bit; else p->subs &= (uint8_t)~bit;
    if (on && (bit & BLE_SUB_VENTUNO)) offerBoard(h);
  }
  // A write to a board->watch characteristic: only the board does that, so it takes the role over.
  void claimBoard(uint16_t h) { if (find(h)) _board = h; }
  // Weaker evidence (subscribe / INFO read): take a vacant role, or one held by an unencrypted link.
  void offerBoard(uint16_t h) {
    Peer* p = find(h);
    if (!p) return;
    Peer* cur = find(_board);
    if (!cur || (!cur->enc && p->enc)) _board = h;
  }

  uint16_t board() const { return _board; }
  bool encrypted(uint16_t h) const { const Peer* p = find(h); return p && p->enc; }
  bool subscribed(uint16_t h, uint8_t bit) const { const Peer* p = find(h); return p && (p->subs & bit); }
  int  count() const { int n = 0; for (auto& p : _p) n += p.used; return n; }

  // The one connection that may receive keystrokes: the OLDEST encrypted link subscribed to the HID input
  // report that does not behave like the board. (Linux on the board subscribes to any keyboard by itself.)
  // Oldest, so that a central which joins later can never steal the keyboard.
  uint16_t keyboard() const {
    const Peer* best = nullptr;
    for (auto& p : _p) {
      if (!p.used || !p.enc || !(p.subs & BLE_SUB_HID)) continue;
      if (p.h == _board || (p.subs & BLE_SUB_VENTUNO)) continue;
      if (!best || p.order < best->order) best = &p;
    }
    return best ? best->h : BLE_NO_CONN;
  }

private:
  struct Peer { uint16_t h; bool used; bool enc; uint8_t subs; uint32_t order; };
  Peer* find(uint16_t h) { for (auto& p : _p) if (p.used && p.h == h) return &p; return nullptr; }
  const Peer* find(uint16_t h) const { for (auto& p : _p) if (p.used && p.h == h) return &p; return nullptr; }
  Peer _p[BLE_PEER_SLOTS];
  uint16_t _board = BLE_NO_CONN;
  uint32_t _order = 0;
};

// May a paste request from connection `from` be served? `kb` is BlePeers::keyboard().
enum class BlePaste : uint8_t { Ok, Locked, NoKeyboard, NotKeyboardHost };
inline BlePaste blePasteCheck(bool vaultLocked, uint16_t kb, uint16_t from) {
  if (vaultLocked) return BlePaste::Locked;              // first: it is the one the user can fix on the watch
  if (kb == BLE_NO_CONN) return BlePaste::NoKeyboard;
  return kb == from ? BlePaste::Ok : BlePaste::NotKeyboardHost;
}

// Vault "site" against the host name sent by the PC: exact (case-insensitive), or one is a parent domain of the
// other at a dot boundary. The parent must itself contain a dot, so "com" never matches "google.com".
inline bool bleDomainMatches(const char* site, const char* domain) {
  if (!site || !domain || !site[0] || !domain[0]) return false;
  char a[64], b[64];
  auto lower = [](const char* in, char* out) {
    size_t i = 0;
    for (; in[i] && i < 63; i++) out[i] = (char)tolower((unsigned char)in[i]);
    out[i] = 0;
  };
  lower(site, a); lower(domain, b);
  if (!strcmp(a, b)) return true;
  const size_t la = strlen(a), lb = strlen(b);
  if (la == lb) return false;
  const char* shortS = la < lb ? a : b;
  const char* longS  = la < lb ? b : a;
  const size_t ls = la < lb ? la : lb, ll = la < lb ? lb : la;
  if (!strchr(shortS, '.')) return false;
  return longS[ll - ls - 1] == '.' && !strcmp(longS + ll - ls, shortS);
}

#ifdef ARDUINO
// Implemented in ble_keyboard_manager.cpp; used by services/ventuno_ble.cpp.
void bleLinkSubscribe(uint16_t conn, uint8_t bit, bool on);
void bleLinkBoardWrite(uint16_t conn);
void bleLinkBoardRead(uint16_t conn);
bool bleLinkSubscribed(uint16_t conn, uint8_t bit);
#endif
