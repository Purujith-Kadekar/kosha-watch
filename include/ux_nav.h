#pragma once
// ═══════════════════════════════════════════════════════════════════════════════
//  ux_nav.h — page stack with iPhone-style navigation
//
//   * push(): the new page slides in from the right while the old one moves left
//     a little (parallax) and dims.
//   * Swipe from the LEFT edge -> back. The page follows the finger; release past
//     ~38 % (or with a quick flick) completes, otherwise it springs back.
//   * Swipe from the RIGHT edge -> forward, to the page you just came back from.
//   * unlock: the lock page slides UP and away; lock: it slides back DOWN.
//   No back buttons anywhere.
// ═══════════════════════════════════════════════════════════════════════════════
#include "ux_theme.h"
#include <functional>

typedef std::function<lv_obj_t*()> UxPageFactory;

void ux_nav_init();                                   // call once, after LVGL init
void ux_nav_touch_feed(lv_indev_t* indev, int x, int y, bool down, uint32_t t_ms);   // raw touch stream -> edge swipes + panel pull
lv_obj_t* ux_nav_new_page();                          // full-screen page on the active screen

void ux_nav_set_root(lv_obj_t* page);                 // first page, no animation (clears everything else)
void ux_nav_push(lv_obj_t* page, UxPageFactory rebuild = nullptr);
bool ux_nav_pop();
void ux_nav_unlock_to(lv_obj_t* page);                // current (lock) page slides up; `page` becomes the root
void ux_nav_lock_to(lv_obj_t* lockPage);              // lockPage slides down over everything; all other pages are destroyed

bool ux_nav_busy();
int  ux_nav_depth();
lv_obj_t* ux_nav_top();

// ── WatchOS shell support (additive; the vault-only build never calls these) ──
void ux_nav_set_floor(int depth);                     // pages [0,depth) are shell pages: unlock_to/lock_to keep them
int  ux_nav_floor();
static const lv_obj_flag_t UX_NAV_OWNS_SWIPE = LV_OBJ_FLAG_USER_1;   // no edge back/forward from touches on this object
uint32_t ux_nav_event_visibility();                   // LVGL event code sent to a page after it was hidden / revealed
void ux_nav_set_pop_hook(void (*fn)(lv_obj_t* revealed));   // called after a pop reveals a page
void ux_nav_pop_to(int depth);                        // instant, no animation (Home)
extern void (*ux_nav_extra_touch)(int x, int y, bool down, uint32_t t_ms);   // raw touch tap-in for shell gestures
