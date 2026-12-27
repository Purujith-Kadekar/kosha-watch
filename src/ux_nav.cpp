#include "ux_nav.h"
#include "ux_widgets.h"
#include "ux_backend.h"
#include "haptic_manager.h"
#include <vector>

// Leaving the vault list closes its search mode (v5.7 "stuck in search" fix).
void ux_list_on_nav_pop();

struct Entry { lv_obj_t* obj; UxPageFactory rebuild; };

static std::vector<Entry> s_stack;
static UxPageFactory s_forward;                       // how to re-create the page we last went back from
static lv_obj_t* s_zoneL = nullptr;
static lv_obj_t* s_zoneR = nullptr;
static bool s_busy = false;
static size_t s_floor = 0;                           // WatchOS: pages [0, s_floor) belong to the shell and are never deleted by lock/unlock
static void (*s_popHook)(lv_obj_t*) = nullptr;       // WatchOS: called after a pop reveals a page
void (*ux_nav_extra_touch)(int, int, bool, uint32_t) = nullptr;   // WatchOS: bottom-edge Home gesture etc.

// ── tuned for 60 Hz + finger tracking ────────────────────────────────────────
// Round 2 (this one): with the 60 fps pipeline the input is now sampled at
// 100 Hz, so fast flicks are finally visible to the gesture engine. But the
// old "activate only after GRAB_PX of drag" rule still ate a short fast
// flick: a 410-px-wide screen crossed in 120 ms moves ~34 px between input
// samples, and if the finger lifts before 6 px accumulate in one direction
// the swipe never even starts. Now the transition ALSO starts immediately on
// a fast enough flick (velocity check alongside the distance check), and the
// settle runs a tighter curve so the whole interaction reads as one motion.
// v5.8 PERF + FEEL:
//  * EDGE_W 18 -> 32 px. A zone only receives the gesture if the FIRST touch
//    sample lands inside it. A quick swipe covers 20-40 px between two
//    controller reports, so with 18 px the first sample was usually already
//    outside the zone and the swipe silently did nothing ("I have to swipe
//    slowly"). 32 px catches fast swipes; rows start at x=16 so only a thin
//    strip of each row is shared with the zone.
//  * PARALLAX / DIM_MAX default to 0. Moving the covered page and fading a
//    full-screen black overlay every frame forces LVGL to repaint BOTH pages
//    and alpha-blend 410x502 px per frame — software rendering cannot do
//    that at 60 fps on an ESP32-S3. With both off, only the page that moves
//    (plus the strip it uncovers) is repainted. Build with
//    -DUX_NAV_PARALLAX=110 -DUX_NAV_DIM=150 to get the old look back.
static const int EDGE_BAND = 56;                       // a swipe may START within this many px of the side
static const float DOMINANCE = 0.7f;                   // inward travel must be >= 0.7 x vertical travel
#ifndef UX_NAV_PARALLAX
#define UX_NAV_PARALLAX 0
#endif
#ifndef UX_NAV_DIM
#define UX_NAV_DIM 0
#endif
static const int PARALLAX = UX_NAV_PARALLAX;           // px the covered page moves while covered
static const int DIM_MAX = UX_NAV_DIM;                 // 0..255 black overlay on the covered page
static const int COMMIT_PCT = 28;                      // % of width to commit a swipe
static const float COMMIT_VEL = 0.25f;                 // px/ms flick velocity to commit (fast flicks!)
static const int GRAB_PX = 5;                          // drag distance before the page starts following
static const float FLICK_VEL = 0.45f;                  // px/ms: instant activate, no GRAB_PX needed
static const uint32_t GESTURE_TIMEOUT_MS = 400;        // press in the zone without action expires

// Sent to a page after nav hid or revealed it, so a page can stop its timers while covered.
static uint32_t s_evVis = 0;
uint32_t ux_nav_event_visibility() { if (!s_evVis) s_evVis = lv_event_register_id(); return s_evVis; }
static void vis_notify(lv_obj_t* page) { lv_obj_send_event(page, (lv_event_code_t)ux_nav_event_visibility(), nullptr); }
static void page_hide(lv_obj_t* page) { lv_obj_add_flag(page, LV_OBJ_FLAG_HIDDEN); vis_notify(page); }
static void abort_transitions();                       // defined with the gesture engine

static lv_obj_t* dim_of(lv_obj_t* page) { return (lv_obj_t*)lv_obj_get_user_data(page); }

// p = 0..1000: 0 -> `above` fully off to the right, 1000 -> `above` fully shown
static void apply_x(lv_obj_t* below, lv_obj_t* above, int32_t p) {
  lv_obj_set_x(above, (UX_W * (1000 - p)) / 1000);
  if (PARALLAX) lv_obj_set_x(below, -(PARALLAX * p) / 1000);
  if (DIM_MAX)  lv_obj_set_style_bg_opa(dim_of(below), (lv_opa_t)((DIM_MAX * p) / 1000), 0);
}

static void dim_show(lv_obj_t* below) {
  lv_obj_t* d = dim_of(below);
  lv_obj_remove_flag(below, LV_OBJ_FLAG_HIDDEN);
  vis_notify(below);
  if (!DIM_MAX) return;                                // no overlay => nothing to show (saves a full-screen object)
  lv_obj_remove_flag(d, LV_OBJ_FLAG_HIDDEN);
  lv_obj_move_foreground(d);
}
static void dim_hide(lv_obj_t* below) {
  lv_obj_t* d = dim_of(below);
  lv_obj_set_style_bg_opa(d, LV_OPA_TRANSP, 0);
  lv_obj_add_flag(d, LV_OBJ_FLAG_HIDDEN);
}

static void update_zones() {
  if (!s_zoneL) return;
  if (s_stack.size() >= 2 && !s_busy) lv_obj_remove_flag(s_zoneL, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(s_zoneL, LV_OBJ_FLAG_HIDDEN);
  if (s_forward && !s_busy)           lv_obj_remove_flag(s_zoneR, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(s_zoneR, LV_OBJ_FLAG_HIDDEN);
}

// ── generic animation of `p` for a pair of pages ─────────────────────────────
struct TrAnim {
  lv_obj_t* below;
  lv_obj_t* above;
  std::function<void()> done;
};
static TrAnim s_tr;

static void tr_exec(void*, int32_t v) { apply_x(s_tr.below, s_tr.above, v); }
static void tr_done(lv_anim_t*) {
  auto d = s_tr.done;
  s_tr.done = nullptr;
  if (d) d();
}

static void tr_animate(lv_obj_t* below, lv_obj_t* above, int32_t from, int32_t to, uint32_t dur,
                       std::function<void()> done) {
  s_busy = true;
  update_zones();
  s_tr.below = below; s_tr.above = above; s_tr.done = done;
  lv_anim_delete(&s_tr, tr_exec);
  lv_anim_t a;
  lv_anim_init(&a);
  lv_anim_set_var(&a, &s_tr);
  lv_anim_set_exec_cb(&a, tr_exec);
  lv_anim_set_values(&a, from, to);
  lv_anim_set_duration(&a, dur);
  lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
  lv_anim_set_completed_cb(&a, tr_done);
  lv_anim_start(&a);
}

// Settle duration scales with remaining distance, capped so even a full-width
// snap finishes inside ~160 ms — a 60 Hz frame every 16 ms means the eye reads
// anything longer as "waiting". Ease-out: fast start, soft landing.
// v5.7: tightened again (70..170 -> 50..140) after on-device feedback that
// page transitions still felt slow.
static uint32_t dur_for(int32_t from, int32_t to) {
  int32_t d = from > to ? from - to : to - from;
  return 50 + (uint32_t)(90 * d / 1000);
}

// ── completion helpers ───────────────────────────────────────────────────────
static void finish_push(lv_obj_t* below) {
  dim_hide(below);
  page_hide(below);
  s_busy = false;
  update_zones();
}
static void finish_pop(lv_obj_t* below, lv_obj_t* above) {
  dim_hide(below);
  lv_obj_set_x(below, 0);
  if (!s_stack.empty() && s_stack.back().obj == above) {
    s_forward = s_stack.back().rebuild;               // remember how to go forward again
    s_stack.pop_back();
  }
  lv_obj_delete_async(above);
  s_busy = false;
  update_zones();
  // The page just revealed (now on top) gets a chance to close its overlays —
  // e.g. the vault list leaves search mode when you back out of a detail page.
  if (!s_stack.empty()) ux_list_on_nav_pop();
  if (s_popHook && !s_stack.empty()) s_popHook(s_stack.back().obj);
}

// ═════════════════════════════════════════════════════════════════════════════
//  public API
// ═════════════════════════════════════════════════════════════════════════════
lv_obj_t* ux_nav_new_page() { return ux_page_new(lv_screen_active()); }
bool ux_nav_busy() { return s_busy; }
int  ux_nav_depth() { return (int)s_stack.size(); }
lv_obj_t* ux_nav_top() { return s_stack.empty() ? nullptr : s_stack.back().obj; }

void ux_nav_set_root(lv_obj_t* page) {
  abort_transitions();
  for (auto& e : s_stack) if (e.obj != page) lv_obj_delete(e.obj);
  s_stack.clear();
  s_floor = 0;
  s_forward = nullptr;
  s_busy = false;
  lv_obj_set_pos(page, 0, 0);
  lv_obj_remove_flag(page, LV_OBJ_FLAG_HIDDEN);
  s_stack.push_back({page, nullptr});
  vis_notify(page);
  update_zones();
}

void ux_nav_push(lv_obj_t* page, UxPageFactory rebuild) {
  if (s_busy || s_stack.empty()) { lv_obj_delete(page); return; }
  lv_obj_t* below = s_stack.back().obj;
  s_stack.push_back({page, rebuild});
  s_forward = nullptr;
  dim_show(below);
  apply_x(below, page, 0);
  lv_obj_move_foreground(page);
  haptics.play(UxHaptic::Click);
  tr_animate(below, page, 0, 1000, 140, [below]() { finish_push(below); });
}

bool ux_nav_pop() {
  if (s_busy || s_stack.size() < 2) return false;
  lv_obj_t* above = s_stack.back().obj;
  lv_obj_t* below = s_stack[s_stack.size() - 2].obj;
  dim_show(below);
  apply_x(below, above, 1000);
  haptics.play(UxHaptic::Back);
  tr_animate(below, above, 1000, 0, 140, [below, above]() { finish_pop(below, above); });
  return true;
}

// lock page slides UP and off; `page` (already built) is revealed underneath
void ux_nav_unlock_to(lv_obj_t* page) {
  if (s_stack.empty()) { ux_nav_set_root(page); return; }
  abort_transitions();
  lv_obj_t* lock = s_stack.back().obj;
  size_t fl = s_floor < s_stack.size() ? s_floor : s_stack.size() - 1;
  for (size_t i = fl; i + 1 < s_stack.size(); i++) lv_obj_delete(s_stack[i].obj);   // shell pages below the floor survive
  s_stack.erase(s_stack.begin() + fl, s_stack.end());
  s_stack.push_back({page, nullptr});
  s_forward = nullptr;
  lv_obj_set_pos(page, 0, 0);
  lv_obj_move_foreground(page);                       // above the shell pages, below the lock page
  lv_obj_move_foreground(lock);
  s_busy = true;
  update_zones();
  lv_anim_t a;
  lv_anim_init(&a);
  lv_anim_set_var(&a, lock);
  lv_anim_set_exec_cb(&a, [](void* o, int32_t v) { lv_obj_set_y((lv_obj_t*)o, v); });
  lv_anim_set_values(&a, 0, -UX_H);
  lv_anim_set_duration(&a, 240);
  lv_anim_set_path_cb(&a, lv_anim_path_ease_in_out);
  lv_anim_set_completed_cb(&a, [](lv_anim_t* an) {
    lv_obj_delete_async((lv_obj_t*)an->var);
    s_busy = false;
    update_zones();
  });
  lv_anim_start(&a);
}

// lock page slides DOWN over the current page, then every other page is destroyed
static lv_obj_t* s_lockSliding = nullptr;             // lock page on its way down, not yet on the stack
void ux_nav_lock_to(lv_obj_t* lockPage) {
  abort_transitions();
  s_lockSliding = lockPage;
  s_forward = nullptr;
  lv_obj_move_foreground(lockPage);
  lv_obj_set_pos(lockPage, 0, -UX_H);
  s_busy = true;
  update_zones();
  lv_anim_t a;
  lv_anim_init(&a);
  lv_anim_set_var(&a, lockPage);
  lv_anim_set_exec_cb(&a, [](void* o, int32_t v) { lv_obj_set_y((lv_obj_t*)o, v); });
  lv_anim_set_values(&a, -UX_H, 0);
  lv_anim_set_duration(&a, 220);
  lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
  lv_anim_set_completed_cb(&a, [](lv_anim_t* an) {
    lv_obj_t* lp = (lv_obj_t*)an->var;
    s_lockSliding = nullptr;
    for (size_t i = s_floor; i < s_stack.size(); i++) if (s_stack[i].obj != lp) lv_obj_delete(s_stack[i].obj);   // drop the app's pages (shell pages below the floor stay)
    if (s_floor < s_stack.size()) s_stack.erase(s_stack.begin() + s_floor, s_stack.end());
    s_stack.push_back({lp, nullptr});
    s_busy = false;
    update_zones();
  });
  lv_anim_start(&a);
}

// ═════════════════════════════════════════════════════════════════════════════
//  edge gestures
// ═════════════════════════════════════════════════════════════════════════════
struct Gesture {
  bool pressed = false;
  bool active = false;       // moved far enough to start a transition
  bool left = false;
  int  startX = 0;
  int  lastX = 0;
  uint32_t lastT = 0;
  float vel = 0;             // px/ms, signed along screen x
  lv_obj_t* below = nullptr;
  lv_obj_t* above = nullptr;
};
static Gesture g;
static bool s_cand = false;                          // the current touch is still a swipe candidate

// Cancel every running transition / tracked swipe BEFORE pages get deleted, so nothing keeps a dangling pointer
// (PWR press or auto-lock in the middle of a slide or a swipe).
static void abort_transitions() {
  bool forwardPage = false;                            // a forward page that is not on the stack yet would leak
  if (g.active && !g.left) forwardPage = true;
  lv_obj_t* orphan = forwardPage ? g.above : nullptr;
  g = Gesture(); s_cand = false;
  if (s_tr.done && s_tr.above) {                       // settle animation still running
    bool onStack = false;
    for (auto& e : s_stack) if (e.obj == s_tr.above) onStack = true;
    if (!onStack) orphan = s_tr.above;
  }
  lv_anim_delete(&s_tr, tr_exec);
  s_tr.done = nullptr; s_tr.above = nullptr;
  if (orphan) lv_obj_delete(orphan);
  if (s_lockSliding) { lv_obj_t* l = s_lockSliding; s_lockSliding = nullptr; lv_obj_delete(l); }   // deleting also drops its animation
  s_busy = false;
}

static void gesture_begin_transition() {
  g.active = true;
  if (g.left) {                                        // BACK: current page follows the finger
    g.above = s_stack.back().obj;
    g.below = s_stack[s_stack.size() - 2].obj;
  } else {                                             // FORWARD: a new page follows the finger from the right
    lv_obj_t* np = s_forward ? s_forward() : nullptr;
    if (!np) { g.active = false; g.pressed = false; return; }
    g.above = np;
    g.below = s_stack.back().obj;
    lv_obj_move_foreground(np);
  }
  dim_show(g.below);
}

// ── gesture engine ───────────────────────────────────────────────────────────
// v5.8: driven by the RAW TOUCH STREAM (ux_nav_touch_feed, called for every
// sample by the touch driver) instead of invisible edge-zone objects.
//   * A zone object only sees a gesture when the FIRST sample lands inside it;
//     a fast swipe (20-40 px between reports) started outside and was ignored,
//     which is why you had to swipe slowly. Now the START point is remembered
//     from the very first sample and may be anywhere within EDGE_BAND px of the
//     side, so fast swipes are recognised like on an iPad.
//   * Sample timestamps come from the touch task, so velocity is correct even
//     when several samples are processed in one frame.
//   * Vertical-dominant movement cancels the candidate so lists still scroll.
static void gest_press(bool left, int x, uint32_t t) {
  g = Gesture();
  g.pressed = true; g.left = left; g.startX = x; g.lastX = x; g.lastT = t;
}

static void gest_move(int x, int dy, uint32_t t) {
  if (!g.pressed) return;
  int dx = g.left ? x - g.startX : g.startX - x;
  if (t != g.lastT) {
    float v = (float)(x - g.lastX) / (float)(int32_t)(t - g.lastT);
    g.vel = 0.5f * g.vel + 0.5f * v;                 // smoothed px/ms, screen-x sign
    g.lastX = x; g.lastT = t;
  }
  if (!g.active) {
    float dirVel = g.left ? g.vel : -g.vel;          // positive = into the gesture
    bool flick = dirVel > FLICK_VEL && dx > 2;
    bool horiz = dx >= (int)(dy * DOMINANCE);
    if (!((dx >= GRAB_PX && horiz) || flick)) return;
    gesture_begin_transition();
    if (!g.active) return;
    haptics.play(UxHaptic::Tick);                    // the page starts following the finger
  }
  if (dx < 0) dx = 0;
  if (dx > UX_W) dx = UX_W;
  int32_t p = g.left ? 1000 - (dx * 1000) / UX_W : (dx * 1000) / UX_W;
  apply_x(g.below, g.above, p);
}

static void gest_release() {
  bool wasActive = g.active;
  g.pressed = false;
  if (!wasActive) return;
  g.active = false;
  // Commit rule (iOS-like): travelled far enough, OR moving in the gesture
  // direction at a reasonable speed, OR the finger's PROJECTED landing point
  // (position + velocity x 120 ms) is past the middle of the screen.
  int dx = g.left ? g.lastX - g.startX : g.startX - g.lastX;
  float dirVel = g.left ? g.vel : -g.vel;
  float projected = (float)dx + (dirVel > 0 ? dirVel * 120.0f : 0.0f);
  bool commit = (dx * 100 / UX_W >= COMMIT_PCT) || dirVel > COMMIT_VEL || projected >= UX_W * 0.5f;
  lv_obj_t* below = g.below; lv_obj_t* above = g.above;
  int32_t cur = lv_obj_get_x(above);                 // current offset of the moving page
  int32_t p = 1000 - (cur * 1000) / UX_W;            // current progress 0..1000

  if (g.left) {
    if (commit) { haptics.play(UxHaptic::Back); tr_animate(below, above, p, 0, dur_for(p, 0), [below, above]() { finish_pop(below, above); }); }
    else        tr_animate(below, above, p, 1000, dur_for(p, 1000), [below]() {
                  dim_hide(below); page_hide(below); s_busy = false; update_zones(); });   // or it keeps animating under the page
  } else {
    if (commit) {
      s_stack.push_back({above, s_forward});         // forward page can itself be re-created later
      s_forward = nullptr;
      haptics.play(UxHaptic::Click);
      tr_animate(below, above, p, 1000, dur_for(p, 1000), [below]() { finish_push(below); });
    } else {
      tr_animate(below, above, p, 0, dur_for(p, 0), [below, above]() {
        dim_hide(below); lv_obj_set_x(below, 0); lv_obj_delete_async(above); s_busy = false; update_zones(); });
    }
  }
}

// a full-screen, visible, non-transparent object on layer_top = a modal dialog
static bool modal_open() {
  lv_obj_t* top = lv_layer_top();
  uint32_t n = lv_obj_get_child_count(top);
  for (uint32_t i = 0; i < n; i++) {
    lv_obj_t* c = lv_obj_get_child(top, i);
    if (lv_obj_has_flag(c, LV_OBJ_FLAG_HIDDEN)) continue;
    if (lv_obj_get_width(c) >= UX_W && lv_obj_get_height(c) >= UX_H &&
        lv_obj_get_style_bg_opa(c, LV_PART_MAIN) > LV_OPA_TRANSP) return true;
  }
  return false;
}

// A sideways drag that starts on a slider (or on anything flagged UX_NAV_OWNS_SWIPE) belongs to that control.
static bool control_owns_swipe(int x, int y) {
  lv_point_t p = {(int32_t)x, (int32_t)y};
  for (lv_obj_t* o = lv_indev_search_obj(lv_screen_active(), &p); o; o = lv_obj_get_parent(o))
    if (lv_obj_check_type(o, &lv_slider_class) || lv_obj_has_flag(o, UX_NAV_OWNS_SWIPE)) return true;
  return false;
}

void ux_panel_touch_feed(lv_indev_t* indev, int x, int y, bool down, uint32_t t);   // ux_panel.cpp
bool ux_panel_is_open();
bool ux_panel_dragging();
void ux_panel_cancel_pull();

void ux_nav_touch_feed(lv_indev_t* indev, int x, int y, bool down, uint32_t t) {
  static bool prev = false, owned = false, left = false, blocked = false;
  static int x0 = 0, y0 = 0;
  if (down && !prev) blocked = modal_open();          // a dialog is up: no swipes, no pull-down, no Home for this touch
  if (ux_nav_extra_touch) ux_nav_extra_touch(x, y, down && !blocked, t);
  ux_scroll_touch_feed(x, y, down, t);                // momentum scrolling: finger velocity
  ux_panel_touch_feed(indev, x, y, down && !blocked, t);   // top-edge pull-down shares the same stream
  if (down && !prev) {                                // finger landed
    x0 = x; y0 = y; s_cand = false; owned = false;
    if (!s_busy && !ux_panel_is_open() && !blocked) {
      if (x0 <= EDGE_BAND && s_stack.size() >= 2)      { s_cand = true; left = true; }
      else if (x0 >= UX_W - EDGE_BAND && s_forward)    { s_cand = true; left = false; }
    }
    if (s_cand && control_owns_swipe(x0, y0)) s_cand = false;
    if (s_cand) gest_press(left, x0, t);
  } else if (down && prev && s_cand) {
    int dxIn = left ? x - x0 : x0 - x;
    int dy = y > y0 ? y - y0 : y0 - y;
    if (!g.active && ux_panel_dragging()) { s_cand = false; g.pressed = false; }          // the pull-down won this touch
    if (s_cand && !g.active && dy > 20 && dy > dxIn * 3 / 2) { s_cand = false; g.pressed = false; }   // vertical: a list scroll, not a swipe
    if (s_cand) {
      gest_move(x, dy, t);
      if (g.active && !owned) { owned = true; ux_panel_cancel_pull(); lv_indev_wait_release(indev); }   // one gesture per touch
    }
  } else if (!down && prev && s_cand) {
    gest_release();
    s_cand = false;
  }
  prev = down;
}

void ux_nav_init() {
  // (edge zones removed in v5.8 — gestures come from ux_nav_touch_feed)
}

// ── WatchOS shell support ────────────────────────────────────────────────────
void ux_nav_set_floor(int depth) { s_floor = depth < 0 ? 0 : (size_t)depth; }
int  ux_nav_floor() { return (int)s_floor; }
void ux_nav_set_pop_hook(void (*fn)(lv_obj_t*)) { s_popHook = fn; }
// Instantly delete every page above `depth` (Home). Cancels a running transition first so no animation callback
// can touch a deleted object.
void ux_nav_pop_to(int depth) {
  if (depth < 1) depth = 1;
  abort_transitions();
  while ((int)s_stack.size() > depth) { lv_obj_delete(s_stack.back().obj); s_stack.pop_back(); }
  if (!s_stack.empty()) { lv_obj_t* t = s_stack.back().obj; lv_obj_remove_flag(t, LV_OBJ_FLAG_HIDDEN); lv_obj_set_x(t, 0); dim_hide(t); vis_notify(t); }
  s_forward = nullptr;
  update_zones();
}
