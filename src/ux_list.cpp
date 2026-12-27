#include "ux_screens.h"
#include "ux_widgets.h"
#include "ux_nav.h"
#include "haptic_manager.h"
#include <vector>
#include <string>
#include <string.h>
#include <stdio.h>
#include <ctype.h>
#include <algorithm>

// ═════════════════════════════════════════════════════════════════════════════
//  Vault list — PORTRAIT: title bar, filter chips (horizontal scroll), kinetic list.
//  Rows use the tap gate (ux_tappable): a scroll that passes over a row can
//  never open it — only a finger that lands and lifts on the spot does.
//
//  SEARCH (v5.5): a search icon sits BEFORE the "All" chip. Tapping it opens a
//  search bar in place of the chip row + a compact QWERTY overlay from the
//  bottom (3 letter rows + a bottom row: 123/symbols, backspace, HIDE — the
//  hide button is the point: drop the keyboard, keep the filtered list, scroll
//  and open the entry you wanted). Typing filters live, case-insensitive,
//  across site/user/url/notes, ranked: starts-with first, then contains.
// ═════════════════════════════════════════════════════════════════════════════
static const int CHIP_Y = 60, CHIP_H = 42;
static const int LIST_Y = 106;
static const int SIDE = 16;                      // list side padding
static const int ROW_H = 72, ROW_GAP = 8;

enum Filter { F_ALL = 0, F_FAV, F_LOGIN, F_CARD, F_ID, F_NOTE, F_TRASH, F_COUNT };
static const char* FILTER_NAMES[F_COUNT] = {"All", "Favorites", "Logins", "Cards", "IDs", "Notes", "Trash"};

struct ListUI {
  uint32_t fingerprint = 0;      // of the rows as last built
  lv_obj_t* page;
  lv_obj_t* bar;
  lv_obj_t* chips[F_COUNT];
  lv_obj_t* list;
  lv_obj_t* empty;
  int filter;
  int counts[F_COUNT];
  std::vector<int> shown;       // vault indices currently listed
  // ── search state ──
  bool searchOn = false;        // search mode active (bar shown instead of chips)
  char query[40];               // current query (NUL-terminated)
  lv_obj_t* searchBtn = nullptr;  // the magnifier chip (before "All")
  lv_obj_t* searchBox = nullptr;  // bar replacing the chip row in search mode
  lv_obj_t* queryLbl = nullptr;   // typed text in the bar
  lv_obj_t* clearBtn = nullptr;   // the X button on the bar (clear / exit)
  lv_obj_t* hitLbl = nullptr;     // "n results" under the bar
  lv_obj_t* kbd = nullptr;       // keyboard overlay (lv_layer_top)
  lv_timer_t* rebuildTimer = nullptr;   // coalesced result rebuild while typing
  lv_obj_t* kbdRows = nullptr;   // 3 letter/symbol rows (children deleted on toggle)
  lv_obj_t* kbdBottom = nullptr; // fixed bottom row: ?123 / backspace / HIDE
  lv_obj_t* kbdToggle = nullptr; // the ?123/ABC key (relabelled on toggle)
  bool kbdRefill = false;       // rows emptied -> fill from the deferred timer
  bool kbdVisible = false;
  bool shifted = false;         // letters vs symbols page
};

static bool matches(const UxEntry& e, int f) {
  if (f == F_TRASH) return e.deleted;
  if (e.deleted) return false;
  switch (f) {
    case F_ALL:   return true;
    case F_FAV:   return e.favorite;
    case F_LOGIN: return e.type == 0;
    case F_CARD:  return e.type == 1;
    case F_ID:    return e.type == 2;
    case F_NOTE:  return e.type == 3;
  }
  return false;
}

// case-insensitive substring: does `hay` contain `needle`?
static bool ci_contains(const char* hay, const char* needle) {
  if (!hay || !needle || !*needle) return true;
  while (*hay) {
    const char* h = hay;
    const char* n = needle;
    while (*h && *n && tolower((unsigned char)*h) == tolower((unsigned char)*n)) { h++; n++; }
    if (!*n) return true;
    hay++;
  }
  return false;
}

static bool ci_starts(const char* hay, const char* needle) {
  if (!hay || !needle || !*needle) return true;
  const char* h = hay, * n = needle;
  while (*h && *n && tolower((unsigned char)*h) == tolower((unsigned char)*n)) { h++; n++; }
  return *n == 0;
}

// does the entry match the query at all? (site / user / url / notes / cardholder)
static bool search_hit(const UxEntry& e, const char* q) {
  if (!q || !*q) return true;
  return ci_contains(e.site, q) || ci_contains(e.user, q) || ci_contains(e.url, q) ||
         ci_contains(e.notes, q) || ci_contains(e.cardholder, q) ||
         ci_contains(e.firstName, q) || ci_contains(e.lastName, q);
}

static int ci_cmp(const char* a, const char* b) {
  while (*a && *b) {
    int d = tolower((unsigned char)*a) - tolower((unsigned char)*b);
    if (d) return d;
    a++; b++;
  }
  return tolower((unsigned char)*a) - tolower((unsigned char)*b);
}

// favourites first, then A-Z. In search mode the query gates everything and
// starts-with hits rank above contains hits.
static void collect(ListUI* u) {
  UxBackend& be = ux_backend();
  int n = be.entryCount();
  for (int f = 0; f < F_COUNT; f++) u->counts[f] = 0;
  u->shown.clear();
  bool searching = u->searchOn && u->query[0];
  struct Item { int idx; bool fav; bool starts; std::string name; };
  std::vector<Item> items;
  for (int i = 0; i < n; i++) {
    UxEntry e;
    if (!be.entryAt(i, e)) continue;
    for (int f = 0; f < F_COUNT; f++) if (matches(e, f)) u->counts[f]++;
    if (u->searchOn && !u->query[0]) continue;         // search open, nothing typed: show NOTHING (was: the whole vault list = the "random passwords" flash)
    if (searching ? search_hit(e, u->query) : matches(e, u->filter))
      items.push_back({i, e.favorite, ci_starts(e.site, u->query), e.site ? e.site : ""});
  }
  std::sort(items.begin(), items.end(), [searching](const Item& a, const Item& b) {
    if (searching) {                       // relevance: starts-with beats contains
      if (a.starts != b.starts) return a.starts;
    }
    if (a.fav != b.fav) return a.fav;
    return ci_cmp(a.name.c_str(), b.name.c_str()) < 0;
  });
  for (auto& it : items) {
    if (searching && u->shown.size() >= 40) break;     // a 1-letter query must not build hundreds of rows
    u->shown.push_back(it.idx);
  }
}

static const char* type_glyph(uint8_t t) {
  switch (t) { case 1: return UX_I_CARD; case 2: return UX_I_IDCARD; case 3: return UX_I_NOTE; default: return nullptr; }
}

static void subtitle(const UxEntry& e, char* out, size_t n) {
  out[0] = 0;
  switch (e.type) {
    case 1: {   // card: masked number
      size_t len = strlen(e.cardNumber);
      if (len >= 4) snprintf(out, n, "\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2 %s", e.cardNumber + len - 4);
      else snprintf(out, n, "Card");
      break;
    }
    case 2: snprintf(out, n, "%s", e.email[0] ? e.email : e.firstName); break;
    case 3: { snprintf(out, n, "%s", e.notes); char* nl = strchr(out, '\n'); if (nl) *nl = 0; break; }
    default: snprintf(out, n, "%s", e.user[0] ? e.user : e.url); break;
  }
}

static void row_action(void* ctx) {
  intptr_t idx = (intptr_t)ctx;
  // If a result is opened straight from the keyboard, drop the keyboard first
  // — it lives on lv_layer_top() and would otherwise float over the detail
  // page. (Search mode itself stays on; coming back returns to the results.)
  extern void ux_list_kbd_hide_if_shown();
  ux_list_kbd_hide_if_shown();
  UxPageFactory make = [idx]() { return ux_detail_page((int)idx); };
  ux_backend().beep(UxBeep::Tick);
  haptics.play(UxHaptic::Click);
  ux_nav_push(make(), make);
}

static void add_row(ListUI* u, int idx) {
  UxEntry e;
  if (!ux_backend().entryAt(idx, e)) return;
  const int w = UX_W - 2 * SIDE;
  lv_obj_t* r = ux_card(u->list, w, ROW_H);
  ux_tappable(r, row_action, (void*)(intptr_t)idx);

  // avatar
  lv_obj_t* av = ux_plain(r, 14, (ROW_H - 48) / 2, 48, 48);
  lv_obj_set_style_radius(av, LV_RADIUS_CIRCLE, 0);
  lv_obj_set_style_bg_opa(av, LV_OPA_COVER, 0);
  const char* glyph = type_glyph(e.type);
  lv_color_t col = ux_color_for(e.site);
  if (glyph) {
    lv_obj_set_style_bg_color(av, ux_pal.surface2, 0);
    lv_obj_t* ic = ux_icon(av, glyph, UX_ICON_S, col);
    lv_obj_center(ic);
  } else {
    lv_obj_set_style_bg_color(av, col, 0);
    char ch[2] = {0, 0};
    ch[0] = (e.site[0] && (unsigned char)e.site[0] < 128) ? (char)toupper((unsigned char)e.site[0]) : '#';
    lv_obj_t* l = ux_label(av, ch, UX_F_BODY_B, lv_color_black());
    lv_obj_center(l);
  }

  // texts
  int textX = 14 + 48 + 14;
  int textW = w - textX - (e.favorite ? 50 : 22);
  lv_obj_t* t = ux_label(r, e.site, UX_F_BODY_B, ux_pal.text);
  lv_obj_set_size(t, textW, lv_font_get_line_height(UX_F_BODY_B));
  lv_label_set_long_mode(t, LV_LABEL_LONG_DOT);
  lv_obj_set_pos(t, textX, 7);
  char sub[64]; subtitle(e, sub, sizeof(sub));
  lv_obj_t* s = ux_label(r, sub, UX_F_CAPTION, ux_pal.text3);
  lv_obj_set_size(s, textW, lv_font_get_line_height(UX_F_CAPTION));
  lv_label_set_long_mode(s, LV_LABEL_LONG_DOT);
  lv_obj_set_pos(s, textX, 41);

  if (e.favorite) {
    lv_obj_t* st = ux_icon(r, UX_I_STAR, UX_ICON_S, ux_pal.accent);
    lv_obj_set_pos(st, w - 40, (ROW_H - 22) / 2);
  }
}

// Deferred, double-queue-safe object deletion (v5.7). Deleting an object
// synchronously from inside its own tap handler freed memory LVGL was still
// dispatching to (the on-device "UI hangs, must reboot"); a plain delete_async
// per child DOUBLE-QUEUES when called twice within one tick (the child list
// only shrinks at the next timer pass) and corrupts the heap. Instead: detach
// the object to lv_layer_sys() NOW (immediately removes it from the parent)
// and one sweeper timer deletes the detached set on the next tick.
static std::vector<lv_obj_t*> s_graveyard;
static void graveyard_sweep(lv_timer_t* t) {
  std::vector<lv_obj_t*> g;
  g.swap(s_graveyard);
  for (lv_obj_t* o : g) lv_obj_delete_async(o);
  lv_timer_pause(t);
}
static void defer_delete(lv_obj_t* o) {
  if (!o) return;
  static lv_timer_t* sweeper = lv_timer_create(graveyard_sweep, 1, nullptr);
  s_graveyard.push_back(o);
  lv_obj_set_parent(o, lv_layer_sys());            // off-screen holding pen
  lv_timer_resume(sweeper);
}

static uint32_t rows_fingerprint();
static void rebuild_rows(ListUI* u) {
  u->fingerprint = rows_fingerprint();
  while (lv_obj_get_child_count(u->list) > 0)
    defer_delete(lv_obj_get_child(u->list, 0));
  collect(u);
  if (u->searchOn) {
    // search mode: no hint / count text — it only overlapped the first result
    lv_obj_add_flag(u->hitLbl, LV_OBJ_FLAG_HIDDEN);
  } else {
    // chip labels with counts
    for (int f = 0; f < F_COUNT; f++) {
      lv_obj_t* l = lv_obj_get_child(u->chips[f], 0);
      char b[32];
      if (f == F_ALL || f == F_FAV || f == F_TRASH) snprintf(b, sizeof(b), "%s  %d", FILTER_NAMES[f], u->counts[f]);
      else snprintf(b, sizeof(b), "%s", FILTER_NAMES[f]);
      lv_label_set_text(l, b);
      if (f == u->filter) lv_obj_add_state(u->chips[f], LV_STATE_CHECKED); else lv_obj_remove_state(u->chips[f], LV_STATE_CHECKED);
    }
  }
  for (int idx : u->shown) add_row(u, idx);
  if (u->shown.empty() && !(u->searchOn && !u->query[0])) {
    lv_label_set_text(lv_obj_get_child(u->empty, 1), u->searchOn && u->query[0] ? "No matches" : "Nothing here");
    lv_obj_remove_flag(u->empty, LV_OBJ_FLAG_HIDDEN);
  } else lv_obj_add_flag(u->empty, LV_OBJ_FLAG_HIDDEN);
  lv_obj_scroll_to_y(u->list, 0, LV_ANIM_OFF);
}

static ListUI* g_list = nullptr;

static void chip_action(void* ctx) {
  ListUI* u = g_list;
  if (!u) return;
  int f = (int)(intptr_t)ctx;
  if (f == u->filter) return;
  u->filter = f;
  ux_backend().beep(UxBeep::Tick);
  haptics.play(UxHaptic::Tick);
  rebuild_rows(u);
  lv_obj_scroll_to_view(u->chips[f], LV_ANIM_ON);
}

// ═════════════════════════════════════════════════════════════════════════════
//  SEARCH — bar + compact keyboard + live filter
//  v5.7 rework, fixing what the first cut got wrong on-device:
//   * the bar is created AFTER the chip row, so it is above it in z-order —
//     the old bar sat UNDER the (transparent, scrollable) chip-row container,
//     which swallowed every tap: the X did nothing, "not responsive";
//   * the X is a real tappable button now: tap once = clear the query, tap
//     again (query already empty) = exit search entirely;
//   * the left-edge back swipe exits search mode (the old build trapped you
//     in it until you locked the watch);
//   * rows are deleted with lv_obj_delete_async only — lv_obj_clean() from
//     inside a row's own event handler was freeing the object LVGL was
//     still dispatching to (the "whole UI hangs, must reboot" report);
//   * keys are wider (44 px, full 3-letter rows fit 410 px) for typing.
// ═════════════════════════════════════════════════════════════════════════════
static void kbd_show(ListUI* u);
static void kbd_hide(ListUI* u);

static void search_apply(ListUI* u) {
  lv_label_set_text(u->queryLbl, u->query[0] ? u->query : "Search vault...");
  lv_obj_set_style_text_color(u->queryLbl, u->query[0] ? ux_pal.text : ux_pal.text3, 0);
  // X turns into a DOWN-arrow when there is nothing to clear: tap = exit.
  lv_label_set_text(lv_obj_get_child(u->clearBtn, 0), u->query[0] ? UX_I_XMARK : UX_I_CHEV_L);
  // The bar text above is instant; the (heavy) list rebuild is coalesced: while
  // typing quickly, only ONE rebuild runs ~90 ms after the last key. Rebuilding
  // every row on every keystroke made typing lag.
  if (u->query[0]) {
    if (u->rebuildTimer) lv_timer_reset(u->rebuildTimer);
    else {
      u->rebuildTimer = lv_timer_create([](lv_timer_t* t) {
        ListUI* uu = (ListUI*)lv_timer_get_user_data(t);
        uu->rebuildTimer = nullptr;
        lv_timer_delete(t);
        rebuild_rows(uu);
      }, 90, u);
    }
  } else {
    if (u->rebuildTimer) { lv_timer_delete(u->rebuildTimer); u->rebuildTimer = nullptr; }
    rebuild_rows(u);                                 // cleared: empty the results at once (no stale list)
  }
}

static void search_type(ListUI* u, char c) {
  size_t len = strlen(u->query);
  if (len + 1 >= sizeof(u->query)) return;
  if (c == ' ' && (len == 0 || u->query[len - 1] == ' ')) return;     // no leading / double spaces
  u->query[len] = c;
  u->query[len + 1] = 0;
  haptics.play(UxHaptic::Tick);
  search_apply(u);
}

static void search_backspace(ListUI* u) {
  size_t len = strlen(u->query);
  if (!len) return;
  u->query[len - 1] = 0;
  haptics.play(UxHaptic::Tick);
  search_apply(u);
}

struct KeyCtx { ListUI* u; char ch; int special; };    // special: 0=char 1=⌫ 2=abc123 3=hide 4=clear
static void key_action(void* ctx);
static void kbd_refill_timer_cb(lv_timer_t* t);
static void search_close(ListUI* u);

// key card destructor: owns its KeyCtx
static void key_del_cb(lv_event_t* e) { delete (KeyCtx*)lv_event_get_user_data(e); }

// v6.1 keyboard: special: 0=char 1=backspace 2=?123/ABC 3=done 5=space
static bool s_bsRepeated = false;                      // a held backspace already deleted: swallow the release tap
static void bs_press_cb(lv_event_t*)  { s_bsRepeated = false; }
static void bs_repeat_cb(lv_event_t* e) {              // held backspace deletes repeatedly, like a phone
  KeyCtx* kc = (KeyCtx*)lv_event_get_user_data(e);
  if (kc && kc->u) { s_bsRepeated = true; search_backspace(kc->u); }
}

static lv_obj_t* make_key(lv_obj_t* parent, const char* label, int x, int y, int w,
                          lv_color_t txtCol, UxTapFn fn, void* ctx, bool icon = false,
                          bool repeat = false) {
  lv_obj_t* k = ux_card(parent, w, 46);
  lv_obj_set_pos(k, x, y);
  // Icons MUST use the icon font: the old code put the backspace/keyboard glyphs in
  // a text-font label, which has no such glyphs -> the empty "tofu" boxes.
  lv_obj_t* l = icon ? ux_icon(k, label, UX_ICON_S, txtCol) : ux_label(k, label, UX_F_SMALL, txtCol);
  lv_obj_center(l);
  lv_obj_add_event_cb(k, key_del_cb, LV_EVENT_DELETE, ctx);
  if (repeat) {
    lv_obj_add_event_cb(k, bs_press_cb, LV_EVENT_PRESSED, nullptr);
    lv_obj_add_event_cb(k, bs_repeat_cb, LV_EVENT_LONG_PRESSED_REPEAT, ctx);
  }
  ux_tappable(k, fn, ctx);
  return k;
}

static const int KB_H = 248;
static const int KEY_W = 34, KEY_GAP = 4, KEY_VGAP = 6;

// The keyboard: rows container (rebuilt on abc<->123 toggle) + fixed bottom row.
//   letters:  q w e r t y u i o p
//              a s d f g h j k l
//               z x c v b n m  [<x]
//   [?123] [        space        ] [Done]
// Keys are inset from the sides so nothing touches the curved glass at the bottom.
static void build_kbd(ListUI* u) {
  if (u->kbd) return;
  lv_obj_t* kb = lv_obj_create(lv_layer_top());
  lv_obj_remove_style_all(kb);
  lv_obj_set_size(kb, UX_W, KB_H);
  lv_obj_set_pos(kb, 0, UX_H);                         // slides up from below
  lv_obj_set_style_bg_color(kb, ux_pal.surface, 0);
  lv_obj_set_style_bg_opa(kb, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(kb, 26, 0);
  lv_obj_remove_flag(kb, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_flag(kb, LV_OBJ_FLAG_CLICKABLE);          // presses on it must not hit the list
  u->kbd = kb;

  const int ROWS_H = 3 * 46 + 2 * KEY_VGAP;            // 150
  u->kbdRows = ux_plain(kb, 0, 12, UX_W, ROWS_H);
  u->kbdBottom = ux_plain(kb, 0, 12 + ROWS_H + KEY_VGAP, UX_W, 46);

  // bottom row: ?123/ABC | space (wide) | Done (accent) — 376 px wide, centred
  const int TOT = 10 * KEY_W + 9 * KEY_GAP;            // 376
  const int X0 = (UX_W - TOT) / 2;
  const int TW = 66, DW = 76;
  const int SW = TOT - TW - DW - 2 * KEY_GAP;
  lv_obj_t* k = make_key(u->kbdBottom, "?123", X0, 0, TW, ux_pal.text2, key_action, new KeyCtx{u, 0, 2});
  u->kbdToggle = k;
  make_key(u->kbdBottom, "space", X0 + TW + KEY_GAP, 0, SW, ux_pal.text2, key_action, new KeyCtx{u, ' ', 5});
  k = make_key(u->kbdBottom, "Done", X0 + TW + KEY_GAP + SW + KEY_GAP, 0, DW, ux_pal.on_accent, key_action, new KeyCtx{u, 0, 3});
  lv_obj_set_style_bg_color(k, ux_pal.accent, 0);
}

// (re)fill the 3 key rows: letters or symbols, per u->shifted.
// The ?123 toggle deletes the old key cards ASYNC (they include the key that was
// just tapped) and schedules this refill one tick later.
static void kbd_fill(ListUI* u) {
  static const char* LETTERS[3][10] = {
    {"q","w","e","r","t","y","u","i","o","p"},
    {"a","s","d","f","g","h","j","k","l", nullptr},
    {"z","x","c","v","b","n","m", nullptr, nullptr, nullptr},
  };
  // only symbols that are useful when searching a vault (no !@#$%&* clutter)
  static const char* SYMBOLS[3][10] = {
    {"1","2","3","4","5","6","7","8","9","0"},
    {"-","_",".","@","/",":","+","&",",", nullptr},
    {"#","(",")","'","\"","?","!", nullptr, nullptr, nullptr},
  };
  const int BSW = 52;                                  // backspace key on the 3rd row
  for (int r = 0; r < 3; r++) {
    const char** row = u->shifted ? SYMBOLS[r] : LETTERS[r];
    int n = 0; while (n < 10 && row[n]) n++;
    if (!n) continue;
    bool bs = (r == 2);
    int total = n * KEY_W + (n - 1) * KEY_GAP + (bs ? KEY_GAP + BSW : 0);
    int x = (UX_W - total) / 2;
    for (int i = 0; i < n; i++) {
      make_key(u->kbdRows, row[i], x, r * (46 + KEY_VGAP), KEY_W, ux_pal.text,
               key_action, new KeyCtx{u, row[i][0], 0});
      x += KEY_W + KEY_GAP;
    }
    if (bs) make_key(u->kbdRows, UX_I_BACKSPACE, x, r * (46 + KEY_VGAP), BSW, ux_pal.text2,
                     key_action, new KeyCtx{u, 0, 1}, true, true);
  }
  lv_obj_t* l = lv_obj_get_child(u->kbdToggle, 0);     // relabel the page toggle
  lv_label_set_text(l, u->shifted ? "ABC" : "?123");
}

static void key_action(void* ctx) {
  KeyCtx* kc = (KeyCtx*)ctx;
  ListUI* u = kc->u;
  if (!u) return;
  switch (kc->special) {
    case 0: search_type(u, kc->ch); break;
    case 5: search_type(u, ' '); break;
    case 1:
      if (s_bsRepeated) { s_bsRepeated = false; break; }   // the hold already deleted; do not delete once more on release
      search_backspace(u);
      break;
    case 2:                                        // toggle letters <-> symbols
      u->shifted = !u->shifted;
      haptics.play(UxHaptic::Tick);
      u->kbdRefill = true;
      while (lv_obj_get_child_count(u->kbdRows) > 0)
        defer_delete(lv_obj_get_child(u->kbdRows, 0));
      lv_timer_create(kbd_refill_timer_cb, 1, u);
      break;
    case 3: kbd_hide(u); break;                    // Done: keyboard down, list stays filtered
    case 4:                                        // the X on the bar: clear the query, or (already empty) leave search
      if (u->query[0]) { u->query[0] = 0; haptics.play(UxHaptic::Tick); search_apply(u); }
      else search_close(u);
      break;
  }
}

// deferred refill: runs one tick after the ?123 toggle deleted the old keys
static void kbd_refill_timer_cb(lv_timer_t* t) {
  ListUI* u = (ListUI*)lv_timer_get_user_data(t);   // v6.1: read BEFORE deleting the timer (was use-after-free)
  lv_timer_delete(t);
  if (!u || !u->kbd || !u->kbdRows) return;
  if (u->kbdRefill && lv_obj_get_child_count(u->kbdRows) == 0) {
    u->kbdRefill = false;
    kbd_fill(u);
  }
}

static void kbd_show(ListUI* u) {
  if (!u->kbd) build_kbd(u);
  if (!u->kbdRows || !lv_obj_get_child_count(u->kbdRows)) kbd_fill(u);  // first show
  u->kbdVisible = true;
  lv_obj_remove_flag(u->kbd, LV_OBJ_FLAG_HIDDEN);
  lv_anim_t a; lv_anim_init(&a);
  lv_anim_set_var(&a, u->kbd);
  lv_anim_set_exec_cb(&a, [](void* o, int32_t v) { lv_obj_set_y((lv_obj_t*)o, v); });
  lv_anim_set_values(&a, UX_H, UX_H - KB_H);
  lv_anim_set_duration(&a, 160);
  lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
  lv_anim_start(&a);
}

static void kbd_hide(ListUI* u) {
  if (!u->kbd || !u->kbdVisible) return;
  u->kbdVisible = false;
  haptics.play(UxHaptic::Back);
  lv_anim_t a; lv_anim_init(&a);
  lv_anim_set_var(&a, u->kbd);
  lv_anim_set_exec_cb(&a, [](void* o, int32_t v) { lv_obj_set_y((lv_obj_t*)o, v); });
  lv_anim_set_values(&a, lv_obj_get_y(u->kbd), UX_H);
  lv_anim_set_duration(&a, 140);
  lv_anim_set_path_cb(&a, lv_anim_path_ease_in);
  lv_anim_set_completed_cb(&a, [](lv_anim_t* an) {
    lv_obj_add_flag((lv_obj_t*)an->var, LV_OBJ_FLAG_HIDDEN);
  });
  lv_anim_start(&a);
}

// enter / leave search mode
static void search_open(ListUI* u) {
  if (u->searchOn) { kbd_show(u); return; }
  u->searchOn = true;
  u->query[0] = 0;
  u->shifted = false;
  lv_obj_add_state(u->searchBtn, LV_STATE_CHECKED);   // keep the magnifier lit
  // hide the whole chip row; the search bar (created AFTER the chip row, so
  // ABOVE it in z-order) takes its place
  for (int f = 0; f < F_COUNT; f++) lv_obj_add_flag(u->chips[f], LV_OBJ_FLAG_HIDDEN);
  lv_obj_remove_flag(u->searchBox, LV_OBJ_FLAG_HIDDEN);
  search_apply(u);
  kbd_show(u);
}

static void search_close(ListUI* u) {
  if (!u->searchOn) return;
  kbd_hide(u);
  u->searchOn = false;
  u->query[0] = 0;
  lv_obj_remove_state(u->searchBtn, LV_STATE_CHECKED);
  lv_obj_add_flag(u->searchBox, LV_OBJ_FLAG_HIDDEN);
  lv_obj_add_flag(u->hitLbl, LV_OBJ_FLAG_HIDDEN);
  for (int f = 0; f < F_COUNT; f++) lv_obj_remove_flag(u->chips[f], LV_OBJ_FLAG_HIDDEN);
  rebuild_rows(u);
}

static void search_btn_action(void*) {
  ListUI* u = g_list;
  if (!u) return;
  ux_backend().beep(UxBeep::Tick);
  if (u->searchOn) search_close(u);
  else             search_open(u);
}

// tap on the bar itself toggles the keyboard back up
static void searchbar_action(void*) {
  ListUI* u = g_list;
  if (!u || !u->searchOn) return;
  if (u->kbdVisible) kbd_hide(u); else kbd_show(u);
}

// Test hook: switch the live list page to a filter (also used by nothing on
// device; the harness uses it to reach a known state).
void ux_list_set_filter(int f) {
  if (!g_list || f < 0 || f >= F_COUNT) return;
  g_list->filter = f;
  rebuild_rows(g_list);
}

// Test hook (harness): drive search mode + typing without depending on where
// the horizontal chip row happens to be scrolled.
void ux_list_search_open_hook()  { if (g_list) search_open(g_list); }
void ux_list_search_close_hook() { if (g_list) search_close(g_list); }
void ux_list_search_type(char c) { if (g_list) search_type(g_list, c); }
void ux_list_search_backspace_hook() { if (g_list) search_backspace(g_list); }
bool ux_list_kbd_visible() { return g_list && g_list->kbdVisible; }
int  ux_list_result_count() { return g_list ? (int)g_list->shown.size() : -1; }
// Search mode active? (the nav layer closes it on back/pop so the user is
// never trapped in search — v5.7's "stuck in search" fix)
bool ux_list_search_active() { return g_list && g_list->searchOn; }
// Query text (harness verification)
const char* ux_list_query() { return g_list ? g_list->query : ""; }

// Used by row_action (defined above the static functions): hide the keyboard
// overlay if it is up. No-op when the list page / search is gone.
void ux_list_kbd_hide_if_shown() { if (g_list && g_list->kbdVisible) kbd_hide(g_list); }

bool ux_list_alive() { return g_list != nullptr; }

// Fingerprint of what the rows show. Entries can change while another page covers the list
// (Dashboard edits from the desktop app), and rows keep entry indices.
static uint32_t rows_fingerprint() {
  uint32_t h = 2166136261u;
  auto mix = [&h](const char* p) { while (p && *p) h = (h ^ (uint8_t)*p++) * 16777619u; h *= 16777619u; };
  UxEntry e;
  const int n = ux_backend().entryCount();
  for (int i = 0; i < n; i++) {
    if (!ux_backend().entryAt(i, e)) continue;
    mix(e.site); mix(e.user);
    h = (h ^ (uint32_t)(e.type * 4 + (e.favorite ? 2 : 0) + (e.deleted ? 1 : 0))) * 16777619u;
  }
  return h;
}

#if defined(OS_ENABLED) && OS_ENABLED
static void menu_action(void*) { ux_nav_push(ux_vault_menu_page()); }
#endif

// Leaving the vault list (back swipe / page pop): leave search mode too, so
// coming back always shows the normal chip row.
void ux_list_on_nav_pop() {
  if (!g_list) return;
  if (g_list->searchOn) search_close(g_list);
  if (rows_fingerprint() != g_list->fingerprint) rebuild_rows(g_list);
}

static void page_delete_cb(lv_event_t* e) {
  ListUI* u = (ListUI*)lv_event_get_user_data(e);
  if (g_list == u) g_list = nullptr;
  if (u->kbd) lv_obj_delete(u->kbd);                   // keyboard lives on lv_layer_top()
  delete u;
}

lv_obj_t* ux_list_page() {
  ListUI* u = new ListUI();
  u->filter = F_ALL;
  u->query[0] = 0;
  u->searchOn = false;
  u->kbdVisible = false;
  u->shifted = false;
  g_list = u;
  u->page = ux_nav_new_page();
  lv_obj_t* page = u->page;

  // ── list first (so the bar and fades sit on top of it) ──
  u->list = ux_plain(page, 0, LIST_Y, UX_W, UX_H - LIST_Y);
  ux_make_scroll_y(u->list);
  lv_obj_add_flag(u->list, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_flex_flow(u->list, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_flex_align(u->list, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_top(u->list, 4, 0);
  lv_obj_set_style_pad_bottom(u->list, 80, 0);       // last row scrolls clear of the rounded bottom corners
  lv_obj_set_style_pad_row(u->list, ROW_GAP, 0);

  // empty state
  u->empty = ux_plain(page, 0, LIST_Y + 60, UX_W, 160);
  lv_obj_t* ei = ux_icon(u->empty, UX_I_SHIELD, UX_ICON_L, ux_pal.text3);
  lv_obj_align(ei, LV_ALIGN_TOP_MID, 0, 0);
  lv_obj_t* et = ux_label(u->empty, "Nothing here", UX_F_SMALL, ux_pal.text3);
  lv_obj_align(et, LV_ALIGN_TOP_MID, 0, 64);
  lv_obj_add_flag(u->empty, LV_OBJ_FLAG_HIDDEN);

  // ── filter chips ── (built BEFORE the search bar: the bar must sit ABOVE it
  // in z-order — the old build had the chip-row container on top, which ate
  // every tap on the bar and its X)
  lv_obj_t* chipRow = ux_plain(page, 0, CHIP_Y, UX_W, CHIP_H);
  lv_obj_add_flag(chipRow, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_flag(chipRow, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_scroll_dir(chipRow, LV_DIR_HOR);
  lv_obj_set_scrollbar_mode(chipRow, LV_SCROLLBAR_MODE_OFF);
  lv_obj_add_flag(chipRow, LV_OBJ_FLAG_SCROLL_MOMENTUM);
  lv_obj_set_flex_flow(chipRow, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(chipRow, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_left(chipRow, SIDE, 0);
  lv_obj_set_style_pad_right(chipRow, SIDE + 30, 0);
  lv_obj_set_style_pad_column(chipRow, 10, 0);

#if defined(OS_ENABLED) && OS_ENABLED
  // vault menu (Dashboard, AP mode, vault settings, lock): only exists once unlocked
  lv_obj_t* menu = lv_obj_create(chipRow);
  lv_obj_remove_style_all(menu);
  lv_obj_add_style(menu, &ux_st_chip, 0);
  lv_obj_set_size(menu, 44, 32);
  lv_obj_remove_flag(menu, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_flag(menu, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_center(ux_icon(menu, UX_I_GEAR, UX_ICON_S, ux_pal.accent));
  ux_tappable(menu, menu_action, nullptr);
#endif

  // search icon FIRST — before the "All" chip, exactly where the original
  // firmware had its SEARCH button (between filter label and FILTER).
  u->searchBtn = lv_obj_create(chipRow);
  lv_obj_remove_style_all(u->searchBtn);
  lv_obj_add_style(u->searchBtn, &ux_st_chip, 0);
  lv_obj_add_style(u->searchBtn, &ux_st_chip_on, LV_STATE_CHECKED);
  lv_obj_set_size(u->searchBtn, 44, 32);
  lv_obj_remove_flag(u->searchBtn, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_flag(u->searchBtn, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_t* sbi = ux_icon(u->searchBtn, UX_I_SEARCH, UX_ICON_S, ux_pal.text2);
  lv_obj_center(sbi);
  ux_tappable(u->searchBtn, search_btn_action, nullptr);

  for (int f = 0; f < F_COUNT; f++) {
    lv_obj_t* c = lv_obj_create(chipRow);
    lv_obj_remove_style_all(c);
    lv_obj_add_style(c, &ux_st_chip, 0);
    lv_obj_add_style(c, &ux_st_chip_on, LV_STATE_CHECKED);
    lv_obj_set_size(c, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_remove_flag(c, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(c, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(c, LV_OBJ_FLAG_EVENT_BUBBLE);
    lv_obj_t* l = lv_label_create(c);
    lv_obj_set_width(l, LV_SIZE_CONTENT);
    lv_label_set_text(l, FILTER_NAMES[f]);
    lv_obj_set_style_text_font(l, UX_F_SMALL, 0);
    ux_tappable(c, chip_action, (void*)(intptr_t)f);
    u->chips[f] = c;
  }

  // ── search bar (hidden until the search icon is tapped) ──
  // Created AFTER the chip row -> higher z-order -> its taps always land.
  u->searchBox = ux_card(page, UX_W - 2 * SIDE, CHIP_H);
  lv_obj_set_pos(u->searchBox, SIDE, CHIP_Y);
  lv_obj_t* sbIcon = ux_icon(u->searchBox, UX_I_SEARCH, UX_ICON_S, ux_pal.accent);
  lv_obj_align(sbIcon, LV_ALIGN_LEFT_MID, 14, 0);
  u->queryLbl = ux_label(u->searchBox, "Search vault...", UX_F_BODY, ux_pal.text3);
  lv_obj_align(u->queryLbl, LV_ALIGN_LEFT_MID, 48, 0);
  lv_obj_set_width(u->queryLbl, UX_W - 2 * SIDE - 60 - 48 - 56);
  lv_label_set_long_mode(u->queryLbl, LV_LABEL_LONG_DOT);
  // The X: tappable CARD key (not a bare label). With a query: clears it.
  // Empty: exits search mode (the label flips to a back-arrow).
  u->clearBtn = ux_card(u->searchBox, 44, 32);
  lv_obj_align(u->clearBtn, LV_ALIGN_RIGHT_MID, -6, 0);
  lv_obj_t* xb = ux_icon(u->clearBtn, UX_I_XMARK, UX_ICON_S, ux_pal.text2);
  lv_obj_center(xb);
  { KeyCtx* cc = new KeyCtx{u, 0, 4};   // freed with the button (leaked 16 B per list open)
    lv_obj_add_event_cb(u->clearBtn, key_del_cb, LV_EVENT_DELETE, cc);
    ux_tappable(u->clearBtn, key_action, cc); }
  ux_tappable(u->searchBox, searchbar_action, nullptr);
  lv_obj_add_flag(u->searchBox, LV_OBJ_FLAG_HIDDEN);
  // hit count under the bar
  u->hitLbl = ux_label(page, "", UX_F_CAPTION, ux_pal.text3);
  lv_obj_set_pos(u->hitLbl, SIDE, CHIP_Y + CHIP_H + 2);
  lv_obj_add_flag(u->hitLbl, LV_OBJ_FLAG_HIDDEN);

  // fades: chip row right edge, list top & bottom
  lv_obj_t* fr = ux_fade(page, UX_W - 36, CHIP_Y, 36, CHIP_H, UX_FADE_RIGHT, ux_pal.bg);
  (void)fr;
  ux_fade(page, 0, LIST_Y, UX_W, 14, UX_FADE_TOP, ux_pal.bg);
  ux_fade(page, 0, UX_H - 40, UX_W, 40, UX_FADE_BOTTOM, ux_pal.bg);

  // ── title bar on top ──
  u->bar = ux_titlebar(page, "Vault");

  rebuild_rows(u);
  lv_obj_add_event_cb(page, page_delete_cb, LV_EVENT_DELETE, u);
  return page;
}
