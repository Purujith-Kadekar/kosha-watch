#include "ux_widgets.h"
#include <math.h>
#include "haptic_manager.h"

// ux_app.cpp (avoid a circular include of ux_screens.h here)
void ux_clocks_changed();
#include <string.h>
#include <stdio.h>
#include <vector>
#include <algorithm>

// ═════════════════════════════════════════════════════════════════════════════
//  tap vs scroll
// ═════════════════════════════════════════════════════════════════════════════
// Problem this solves: on release, LVGL sends a click to the object under the
// finger EVEN IF the finger just dragged a list 80 px — the release position is
// what counts. On a small watch glass every scroll passes over rows, so
// scrolling kept "opening" entries by mistake.
//
// The gate: remember where the finger landed (PRESSED) and on RELEASED only
// fire the action when
//   * the finger moved < UX_TAP_SLACK_PX from the press point, AND
//   * no scrollable ancestor actually scrolled while the finger was down.
// Actions are plain void(*)(void*) functions — no synthetic LVGL events, no
// re-entrancy. Every clean tap also gets a haptic tick, so the watch always
// confirms a choice physically.
struct TapGate {
  UxTapFn fn;
  void* ctx;
  lv_point_t pressPt;
  int pressScrollY;
  bool moved;
  bool scrollableSeen;
};
static void tap_delete_cb(lv_event_t* e) { delete (TapGate*)lv_event_get_user_data(e); }

static void tap_gate_cb(lv_event_t* e) {
  TapGate* g = (TapGate*)lv_event_get_user_data(e);
  lv_event_code_t code = lv_event_get_code(e);
  lv_obj_t* target = (lv_obj_t*)lv_event_get_current_target(e);

  if (code == LV_EVENT_PRESSED) {
    lv_indev_t* indev = lv_indev_active();
    if (indev) lv_indev_get_point(indev, &g->pressPt);
    g->moved = false;
    // Remember the scroll offset of every ancestor (and the object itself) at
    // press time; any change by release time means "this was a scroll".
    g->pressScrollY = 0;
    lv_obj_t* p = target;
    while (p) {
      g->pressScrollY += (int)lv_obj_get_scroll_y(p) + (int)lv_obj_get_scroll_x(p) * 100000;
      p = lv_obj_get_parent(p);
    }
    return;
  }
  if (code == LV_EVENT_PRESSING && !g->moved) {
    lv_indev_t* indev = lv_indev_active();
    if (!indev) return;
    lv_point_t pt;
    lv_indev_get_point(indev, &pt);
    int dx = pt.x - g->pressPt.x, dy = pt.y - g->pressPt.y;
    if (dx * dx + dy * dy > UX_TAP_SLACK_PX * UX_TAP_SLACK_PX) g->moved = true;
    return;
  }
  if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
    if (code == LV_EVENT_PRESS_LOST) return;              // finger left the widget: not a tap
    if (g->moved) return;                                 // finger drifted: not a tap
    if (ux_scroll_touch_stopped_glide()) return;          // this touch only caught a gliding list (like iOS)
    // Any ancestor scrolled while the finger was down?
    int nowScroll = 0;
    lv_obj_t* p = target;
    while (p) {
      nowScroll += (int)lv_obj_get_scroll_y(p) + (int)lv_obj_get_scroll_x(p) * 100000;
      p = lv_obj_get_parent(p);
    }
    // A scroll caused by THIS finger moves the list a lot; the elastic
    // snap-back of a PREVIOUS scroll can still drift a few px while the
    // finger is down. Tolerate the drift, block the real scrolls.
    int drift = nowScroll - g->pressScrollY;
    if (drift < 0) drift = -drift;
    if (drift > 4) return;                              // list moved: not a tap
    haptics.play(UxHaptic::Tick);                         // physical confirmation of the choice
    if (g->fn) g->fn(g->ctx);
    return;
  }
}

void ux_tappable(lv_obj_t* obj, UxTapFn fn, void* ctx) {
  lv_obj_add_flag(obj, LV_OBJ_FLAG_CLICKABLE);
  TapGate* g = new TapGate();
  g->fn = fn; g->ctx = ctx; g->moved = false; g->pressScrollY = 0;
  lv_obj_add_event_cb(obj, tap_gate_cb, LV_EVENT_ALL, g);
  lv_obj_add_event_cb(obj, tap_delete_cb, LV_EVENT_DELETE, g);
}



// ═════════════════════════════════════════════════════════════════════════════
//  basics
// ═════════════════════════════════════════════════════════════════════════════
lv_obj_t* ux_page_new(lv_obj_t* parent) {
  lv_obj_t* p = lv_obj_create(parent);
  lv_obj_remove_style_all(p);
  lv_obj_add_style(p, &ux_st_page, 0);
  lv_obj_set_size(p, UX_W, UX_H);
  lv_obj_set_pos(p, 0, 0);
  lv_obj_remove_flag(p, LV_OBJ_FLAG_SCROLLABLE);
  // overlay used by the navigation engine to dim a page that is covered
  lv_obj_t* dim = lv_obj_create(p);
  lv_obj_remove_style_all(dim);
  lv_obj_set_size(dim, UX_W, UX_H);
  lv_obj_set_style_bg_color(dim, lv_color_black(), 0);
  lv_obj_set_style_bg_opa(dim, LV_OPA_TRANSP, 0);
  lv_obj_remove_flag(dim, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_remove_flag(dim, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_flag(dim, LV_OBJ_FLAG_HIDDEN);
  lv_obj_set_user_data(p, dim);
  return p;
}

lv_obj_t* ux_label(lv_obj_t* parent, const char* txt, const lv_font_t* f, lv_color_t c) {
  lv_obj_t* l = lv_label_create(parent);
  lv_label_set_text(l, txt ? txt : "");
  lv_obj_set_style_text_font(l, f, 0);
  lv_obj_set_style_text_color(l, c, 0);
  return l;
}

lv_obj_t* ux_icon(lv_obj_t* parent, const char* glyph, const lv_font_t* f, lv_color_t c) {
  return ux_label(parent, glyph, f, c);
}

lv_obj_t* ux_plain(lv_obj_t* parent, int x, int y, int w, int h) {
  lv_obj_t* o = lv_obj_create(parent);
  lv_obj_remove_style_all(o);
  lv_obj_set_pos(o, x, y);
  lv_obj_set_size(o, w, h);
  lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_remove_flag(o, LV_OBJ_FLAG_CLICKABLE);
  return o;
}

// ═════════════════════════════════════════════════════════════════════════════
//  Momentum scrolling (v6.0) — the model phone OSes use
//  * velocity is measured from the last ~100 ms of REAL timestamped finger samples
//    (LVGL's own throw used ONE per-frame delta, which is noisy and, now that
//    several samples arrive per frame, was simply wrong -> unpredictable flicks)
//  * after release the velocity decays exponentially, v(t) = v0 * r^t with r per
//    millisecond (iOS: 0.998). Distance travelled = v0 / -ln(r) / 1000: a slight
//    swipe moves a little, a hard flick glides far, in proportion.
//  * time based (not frame based) and sub-pixel, so it is the same on a slow or a
//    fast frame and has no integer-rounding steps (that was the jitter).
//  * hitting an end: the glide's remaining speed becomes a small rubber-band
//    overshoot that a critically damped spring pulls back (no hard stop).
//  * touching the list while it glides stops it dead, and that touch is not a tap.
// ═════════════════════════════════════════════════════════════════════════════
#ifndef UX_SCROLL_DECEL
#define UX_SCROLL_DECEL 0.9978f        // velocity kept per ms (iOS "normal" = 0.998). Lower = shorter glide
#endif
#ifndef UX_SCROLL_MIN_V
#define UX_SCROLL_MIN_V 70.0f          // px/s: slower releases just stop (no tiny drifting)
#endif
static const float SC_MAX_V = 7000.0f;     // px/s cap
static const float SC_STOP_V = 16.0f;      // px/s: glide ends
static const float SC_OMEGA = 15.0f;       // rad/s of the end-bounce spring
static const float SC_BOUNCE_GAIN = 0.30f; // fraction of the speed that becomes overshoot

struct Mom {
  lv_obj_t* o = nullptr;
  float pos = 0, v = 0, lo = 0, hi = 0;
  uint32_t last = 0;
  bool bounce = false;
  float edge = 0, off = 0, w = 0;
  lv_timer_t* tm = nullptr;
};
static Mom s_mom;
static bool s_stoppedGlide = false;

struct FSample { int y; uint32_t t; };
static FSample s_fh[10];
static int s_fn = 0;
static float s_relV = 0;
static uint32_t s_relT = 0;
static bool s_relValid = false;

bool ux_scroll_touch_stopped_glide() { return s_stoppedGlide; }

static void mom_stop() {
  if (s_mom.tm) { lv_timer_delete(s_mom.tm); s_mom.tm = nullptr; }
  s_mom.o = nullptr;
}
static void mom_apply(float p) {
  if (!s_mom.o) return;
  int32_t cur = lv_obj_get_scroll_y(s_mom.o);
  int32_t want = (int32_t)lroundf(p);
  if (want != cur) lv_obj_scroll_by(s_mom.o, 0, -(want - cur), LV_ANIM_OFF);
}
static void mom_tick(lv_timer_t*) {
  if (!s_mom.o) { mom_stop(); return; }
  uint32_t now = lv_tick_get();
  float dt = (float)(int32_t)(now - s_mom.last);
  if (dt < 1.0f) return;
  if (dt > 64.0f) dt = 64.0f;                         // a long stall must not teleport the list
  s_mom.last = now;
  if (!s_mom.bounce) {
    s_mom.v *= powf(UX_SCROLL_DECEL, dt);
    s_mom.pos += s_mom.v * dt / 1000.0f;
    if (s_mom.pos < s_mom.lo || s_mom.pos > s_mom.hi) {
      bool top = s_mom.pos < s_mom.lo;
      s_mom.edge = top ? s_mom.lo : s_mom.hi;
      s_mom.off = s_mom.pos - s_mom.edge;
      s_mom.w = s_mom.v * SC_BOUNCE_GAIN;
      s_mom.bounce = true;
    } else {
      mom_apply(s_mom.pos);
      if (fabsf(s_mom.v) < SC_STOP_V) mom_stop();
      return;
    }
  }
  float left = dt / 1000.0f;                          // critically damped spring, 8 ms sub-steps (stable)
  while (left > 0.0f) {
    float h = left > 0.008f ? 0.008f : left;
    float acc = -SC_OMEGA * SC_OMEGA * s_mom.off - 2.0f * SC_OMEGA * s_mom.w;
    s_mom.w += acc * h;
    s_mom.off += s_mom.w * h;
    left -= h;
  }
  mom_apply(s_mom.edge + s_mom.off);
  if (fabsf(s_mom.off) < 0.6f && fabsf(s_mom.w) < 8.0f) { mom_apply(s_mom.edge); mom_stop(); }
}
static void mom_start(lv_obj_t* o, float v) {
  mom_stop();
  s_mom.o = o;
  s_mom.pos = (float)lv_obj_get_scroll_y(o);
  s_mom.lo = 0;
  s_mom.hi = s_mom.pos + (float)lv_obj_get_scroll_bottom(o);
  if (s_mom.hi < 0) s_mom.hi = 0;
  if (v > SC_MAX_V) v = SC_MAX_V;
  if (v < -SC_MAX_V) v = -SC_MAX_V;
  s_mom.v = v; s_mom.bounce = false;
  s_mom.last = lv_tick_get();
  s_mom.tm = lv_timer_create(mom_tick, 16, nullptr);
}

// Fed with every raw touch sample (from ux_nav_touch_feed, i.e. the touch driver).
void ux_scroll_touch_feed(int /*x*/, int y, bool down, uint32_t t) {
  static bool prev = false;
  if (down && !prev) {                                // finger landed
    s_fn = 0; s_relValid = false;
    s_stoppedGlide = (s_mom.o != nullptr);            // caught a gliding list: freeze it, don't tap
    if (s_mom.o) mom_stop();
  }
  if (down) {
    if (s_fn == 10) { for (int i = 1; i < 10; i++) s_fh[i - 1] = s_fh[i]; s_fn = 9; }
    s_fh[s_fn].y = y; s_fh[s_fn].t = t; s_fn++;
  } else if (prev && s_fn >= 2) {                     // release: finger velocity over the last ~100 ms
    FSample last = s_fh[s_fn - 1];
    float v = 0;
    if ((int32_t)(t - last.t) <= 80) {                // finger was still moving when it lifted
      int i0 = s_fn - 1;
      while (i0 > 0 && (int32_t)(last.t - s_fh[i0 - 1].t) <= 100) i0--;
      int32_t dtm = (int32_t)(last.t - s_fh[i0].t);
      if (dtm >= 8) v = -(float)(last.y - s_fh[i0].y) * 1000.0f / (float)dtm;   // content moves with the finger
    }
    s_relV = v; s_relT = lv_tick_get(); s_relValid = true;
  }
  prev = down;
}

static void scroll_evt_cb(lv_event_t* e) {
  lv_event_code_t code = lv_event_get_code(e);
  lv_obj_t* o = (lv_obj_t*)lv_event_get_current_target(e);
  if (code == LV_EVENT_DELETE) { if (s_mom.o == o) mom_stop(); return; }
  if (code != LV_EVENT_SCROLL_END || !s_relValid) return;
  s_relValid = false;
  if (lv_tick_elaps(s_relT) > 150) return;            // not the end of THIS finger's scroll
  float v = s_relV;
  if (fabsf(v) < UX_SCROLL_MIN_V) return;
  if (lv_obj_get_scroll_y(o) < 0 || lv_obj_get_scroll_bottom(o) < 0) return;   // released overscrolled: LVGL's spring-back handles it
  mom_start(o, v);
}

void ux_make_scroll_y(lv_obj_t* o) {
  lv_obj_add_flag(o, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_scroll_dir(o, LV_DIR_VER);
  lv_obj_set_scrollbar_mode(o, LV_SCROLLBAR_MODE_OFF);
  lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLL_MOMENTUM);   // LVGL's throw is replaced by the momentum engine above
  lv_obj_add_flag(o, LV_OBJ_FLAG_SCROLL_ELASTIC);       // rubber-band while DRAGGING past an end
  lv_obj_add_event_cb(o, scroll_evt_cb, LV_EVENT_ALL, nullptr);
  lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLL_CHAIN);
}

lv_obj_t* ux_card(lv_obj_t* parent, int w, int h) {
  lv_obj_t* c = lv_obj_create(parent);
  lv_obj_remove_style_all(c);
  lv_obj_add_style(c, &ux_st_card, 0);
  lv_obj_add_style(c, &ux_st_card_pr, LV_STATE_PRESSED);
  lv_obj_set_size(c, w, h);
  lv_obj_remove_flag(c, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_flag(c, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_style_transform_pivot_x(c, w / 2, 0);
  lv_obj_set_style_transform_pivot_y(c, h / 2, 0);
  return c;
}

// ═════════════════════════════════════════════════════════════════════════════
//  fades
// ═════════════════════════════════════════════════════════════════════════════
static lv_grad_dsc_t s_grad[4];
static lv_color_t s_grad_color[4];
static bool s_grad_ready[4] = {false, false, false, false};

lv_obj_t* ux_fade(lv_obj_t* parent, int x, int y, int w, int h, UxFadeDir dir, lv_color_t color) {
  // One gradient descriptor per direction is shared; the colour is baked in at first
  // use (all fades are on a black background).
  int d = (int)dir;
  if (!s_grad_ready[d]) {
    lv_grad_dsc_t& g = s_grad[d];
    memset(&g, 0, sizeof(g));
    g.dir = (dir == UX_FADE_LEFT || dir == UX_FADE_RIGHT) ? LV_GRAD_DIR_HOR : LV_GRAD_DIR_VER;
    g.stops_count = 2;
    bool opaqueFirst = (dir == UX_FADE_TOP || dir == UX_FADE_LEFT);   // opaque at the edge, clear inwards
    g.stops[0].color = color; g.stops[0].opa = opaqueFirst ? LV_OPA_COVER : LV_OPA_TRANSP; g.stops[0].frac = 0;
    g.stops[1].color = color; g.stops[1].opa = opaqueFirst ? LV_OPA_TRANSP : LV_OPA_COVER; g.stops[1].frac = 255;
    s_grad_color[d] = color;
    s_grad_ready[d] = true;
  }
  lv_obj_t* o = lv_obj_create(parent);
  lv_obj_remove_style_all(o);
  lv_obj_set_pos(o, x, y);
  lv_obj_set_size(o, w, h);
  lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_grad(o, &s_grad[d], 0);
  lv_obj_remove_flag(o, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
  return o;
}

// ═════════════════════════════════════════════════════════════════════════════
//  marquee
// ═════════════════════════════════════════════════════════════════════════════
struct UxMq {
  lv_obj_t* box;
  lv_obj_t* a;
  lv_obj_t* b;
  lv_obj_t* fadeL;
  lv_obj_t* fadeR;
  const lv_font_t* font;
  int boxW;
  int textW;
  int gap;
  bool center;
  bool running;
};
static const int MQ_GAP = 70;            // space between the end of the text and its repeat
static const int MQ_SPEED = 48;          // px per second
static const int MQ_LOOPS = 2;           // passes before it rests (battery)
static const int MQ_START_DELAY = 1300;  // pause before scrolling starts (and between loops)

static void mq_exec(void* var, int32_t v) {
  UxMq* m = (UxMq*)var;
  lv_obj_set_x(m->a, -v);
  lv_obj_set_x(m->b, m->textW + m->gap - v);
}

static void mq_stop(UxMq* m) {
  lv_anim_delete(m, mq_exec);
  m->running = false;
}

static void mq_delete_cb(lv_event_t* e) {
  UxMq* m = (UxMq*)lv_event_get_user_data(e);
  if (!m) return;
  lv_anim_delete(m, mq_exec);
  delete m;
}

lv_obj_t* ux_marquee(lv_obj_t* parent, int w, const lv_font_t* f, lv_color_t c, bool center, lv_color_t fadeColor) {
  UxMq* m = new UxMq();
  m->font = f; m->boxW = w; m->textW = 0; m->gap = MQ_GAP; m->center = center; m->running = false;

  lv_obj_t* box = lv_obj_create(parent);
  lv_obj_remove_style_all(box);
  lv_obj_set_size(box, w, lv_font_get_line_height(f) + 2);
  lv_obj_remove_flag(box, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_remove_flag(box, LV_OBJ_FLAG_CLICKABLE);
  m->box = box;

  for (int i = 0; i < 2; i++) {
    lv_obj_t* l = lv_label_create(box);
    lv_obj_set_width(l, LV_SIZE_CONTENT);
    lv_label_set_long_mode(l, LV_LABEL_LONG_CLIP);
    lv_obj_set_style_text_font(l, f, 0);
    lv_obj_set_style_text_color(l, c, 0);
    lv_obj_set_pos(l, 0, 0);
    if (i == 0) m->a = l; else m->b = l;
  }
  const int fw = 22;
  m->fadeL = ux_fade(box, 0, 0, fw, lv_font_get_line_height(f) + 2, UX_FADE_LEFT, fadeColor);
  m->fadeR = ux_fade(box, w - fw, 0, fw, lv_font_get_line_height(f) + 2, UX_FADE_RIGHT, fadeColor);
  lv_obj_add_flag(m->fadeL, LV_OBJ_FLAG_HIDDEN);
  lv_obj_add_flag(m->fadeR, LV_OBJ_FLAG_HIDDEN);

  lv_obj_set_user_data(box, m);
  lv_obj_add_event_cb(box, mq_delete_cb, LV_EVENT_DELETE, m);
  return box;
}

void ux_marquee_set_color(lv_obj_t* box, lv_color_t c) {
  UxMq* m = (UxMq*)lv_obj_get_user_data(box);
  if (!m) return;
  lv_obj_set_style_text_color(m->a, c, 0);
  lv_obj_set_style_text_color(m->b, c, 0);
}

void ux_marquee_set(lv_obj_t* box, const char* text) {
  UxMq* m = (UxMq*)lv_obj_get_user_data(box);
  if (!m) return;
  if (!text) text = "";
  mq_stop(m);
  lv_label_set_text(m->a, text);
  lv_label_set_text(m->b, text);
  m->textW = lv_text_get_width(text, (uint32_t)strlen(text), m->font, 0);

  if (m->textW <= m->boxW) {                       // fits: static
    lv_obj_add_flag(m->b, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(m->fadeL, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(m->fadeR, LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_x(m->a, m->center ? (m->boxW - m->textW) / 2 : 0);
    return;
  }
  // too long: circular marquee
  lv_obj_remove_flag(m->b, LV_OBJ_FLAG_HIDDEN);
  lv_obj_remove_flag(m->fadeL, LV_OBJ_FLAG_HIDDEN);
  lv_obj_remove_flag(m->fadeR, LV_OBJ_FLAG_HIDDEN);
  lv_obj_move_foreground(m->fadeL);
  lv_obj_move_foreground(m->fadeR);
  lv_obj_set_x(m->a, 0);
  lv_obj_set_x(m->b, m->textW + m->gap);

  int travel = m->textW + m->gap;
  lv_anim_t an;
  lv_anim_init(&an);
  lv_anim_set_var(&an, m);
  lv_anim_set_exec_cb(&an, mq_exec);
  lv_anim_set_values(&an, 0, travel);
  lv_anim_set_duration(&an, (uint32_t)((int64_t)travel * 1000 / MQ_SPEED));
  lv_anim_set_delay(&an, MQ_START_DELAY);
  lv_anim_set_path_cb(&an, lv_anim_path_linear);
  // BATTERY: was INFINITE. A looping marquee keeps LVGL rendering ~50 times a
  // second for as long as the page is open (almost every page has a title that
  // scrolls), so the CPU could never idle. Two passes are enough to read the
  // title; it then rests on the start of the text (the final frame of the loop
  // is visually identical to frame 0 because the text repeats).
  lv_anim_set_repeat_count(&an, MQ_LOOPS);
  lv_anim_set_repeat_delay(&an, MQ_START_DELAY);
  lv_anim_start(&an);
  m->running = true;
}

// ═════════════════════════════════════════════════════════════════════════════
//  title bar + live status
// ═════════════════════════════════════════════════════════════════════════════
struct UxBar {
  lv_obj_t* bar;
  lv_obj_t* title;      // marquee box
  lv_obj_t* timeRow;    // right-aligned flex row holding digits + AM/PM
  lv_obj_t* time;       // digits
  lv_obj_t* timeSub;    // AM/PM suffix, smaller font (12h mode only)
  lv_obj_t* battIcon;
  lv_obj_t* battTxt;
  lv_obj_t* ble;        // Bluetooth dot — LEFT cluster, next to the battery
  int lastMinute;
  int lastBatt;
  bool lastChg;
  bool lastBle;
  bool last12h;         // clock mode at last paint (12/24 flip forces a redraw)
};
static std::vector<UxBar*> s_bars;

static void bar_delete_cb(lv_event_t* e) {
  UxBar* b = (UxBar*)lv_event_get_user_data(e);
  s_bars.erase(std::remove(s_bars.begin(), s_bars.end(), b), s_bars.end());
  delete b;
}

static const char* batt_glyph(int pct) {
  if (pct > 87) return UX_I_BATT_FULL;
  if (pct > 62) return UX_I_BATT_3Q;
  if (pct > 37) return UX_I_BATT_HALF;
  if (pct > 12) return UX_I_BATT_1Q;
  return UX_I_BATT_EMPTY;
}

static void bar_update(UxBar* b, bool force) {
  UxBackend& be = ux_backend();
  UxClock c = be.now();
  int mm = c.valid ? c.hour * 60 + c.minute : -1;
  bool t12 = be.time12h();
  if (force || mm != b->lastMinute || t12 != b->last12h) {
    b->lastMinute = mm;
    b->last12h = t12;
    if (c.valid) {
      char digits[16], sub[8];
      ux_format_time(digits, sizeof(digits), c.hour, c.minute, sub, sizeof(sub));
      lv_label_set_text(b->time, digits);
      lv_label_set_text(b->timeSub, sub);              // "" in 24h mode
    } else {
      lv_label_set_text(b->time, "--:--");
      lv_label_set_text(b->timeSub, "");
    }
  }
  int pct = be.batteryPercent();
  bool chg = be.charging();
  if (force || pct != b->lastBatt || chg != b->lastChg) {
    b->lastBatt = pct; b->lastChg = chg;
    lv_label_set_text(b->battIcon, chg ? UX_I_BOLT : batt_glyph(pct));
    lv_obj_set_style_text_color(b->battIcon, chg ? ux_pal.ok : (pct <= 15 ? ux_pal.danger : ux_pal.text2), 0);
    lv_label_set_text_fmt(b->battTxt, "%d%%", pct);
    lv_obj_set_style_text_color(b->battTxt, pct <= 15 && !chg ? ux_pal.danger : ux_pal.text2, 0);
  }
  bool ble = be.bleConnected();
  if (force || ble != b->lastBle) {
    b->lastBle = ble;
    if (ble) lv_obj_remove_flag(b->ble, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(b->ble, LV_OBJ_FLAG_HIDDEN);
  }
}

void ux_status_refresh() {
  for (UxBar* b : s_bars) bar_update(b, false);
}

void ux_status_refresh_all() {
  // Called when the clock MODE changes (12/24h, time zone): repaint every
  // title bar immediately, and broadcast to the lock screen and control panel
  // (they refresh their own clocks through ux_screens.h hooks).
  for (UxBar* b : s_bars) bar_update(b, true);
  ux_clocks_changed();
}

lv_obj_t* ux_titlebar(lv_obj_t* page, const char* title) {
  UxBar* b = new UxBar();
  b->lastMinute = -2; b->lastBatt = -1; b->lastChg = false; b->lastBle = false; b->last12h = false;

  // ── geometry, from MEASURED font widths (see tools/ux_harness/measure.c) ──
  //   inter_24 "10:59" = 61 px; inter_20 "AM" = 33 px, gap 4  ->  ~98 px clock
  //   inter_20 "100%"  = 54 px; battery icon = 20 px, gap 8   ->  82 px left cluster
  // v5.7 12-HOUR FIX: the clock used to be two separately positioned labels
  // ("AM" glued to the digits, "AM9:41"). It is now ONE right-aligned flex
  // row: [digits][small AM/PM] — the suffix only exists in 12h mode and the
  // whole group is right-anchored, so both modes line up on the same edge.
  const int INSET   = ux_safe_x() < 24 ? 24 : ux_safe_x();   // corner-safe edge
  const int CLOCK_W = 108;    // 61 px digits + 33 px AM/PM + gaps (24h uses less)
  const int LEFT_W  = 110;    // 20 icon + 54 "100%" + 20 dot + gaps
  int titleW = UX_W - 2 * INSET - CLOCK_W - LEFT_W;
  if (titleW < 60) titleW = 60;                              // extremely safe inset: title clips first

  lv_obj_t* bar = ux_plain(page, 0, 0, UX_W, UX_TITLE_H);
  b->bar = bar;

  // left cluster (all of it left of the title): [batt icon][100%][bt dot]
  b->battIcon = ux_icon(bar, UX_I_BATT_FULL, UX_ICON_S, ux_pal.text2);
  lv_obj_set_pos(b->battIcon, INSET, 19);
  b->battTxt = ux_label(bar, "100%", UX_F_CAPTION, ux_pal.text2);
  lv_obj_set_pos(b->battTxt, INSET + 28, 17);
  lv_obj_set_width(b->battTxt, 56);
  lv_label_set_long_mode(b->battTxt, LV_LABEL_LONG_CLIP);
  // Bluetooth dot: directly after the percent text, INSIDE the left cluster —
  // it can never collide with the title marquee, whatever the battery shows.
  b->ble = ux_icon(bar, UX_I_BLUETOOTH, UX_ICON_S, ux_pal.accent);   // shown only while connected
  lv_obj_set_pos(b->ble, INSET + 28 + 58, 19);

  // centre: marquee title (starts after the left cluster, ends before the clock)
  b->title = ux_marquee(bar, titleW, UX_F_TITLE, ux_pal.text, true, ux_pal.bg);
  lv_obj_set_pos(b->title, INSET + LEFT_W, 13);
  ux_marquee_set(b->title, title);

  // right cluster: ONE right-aligned flex row — digits then AM/PM suffix.
  // In 24h mode the suffix label is empty, so the digits right-align to the
  // inset edge exactly as before; in 12h mode the pair reads "9:41 AM".
  b->timeRow = ux_plain(bar, UX_W - INSET - CLOCK_W, 12, CLOCK_W, 36);
  lv_obj_set_flex_flow(b->timeRow, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(b->timeRow, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(b->timeRow, 5, 0);
  b->time = ux_label(b->timeRow, "--:--", UX_F_SMALL, ux_pal.text2);
  lv_obj_set_width(b->time, LV_SIZE_CONTENT);
  lv_label_set_long_mode(b->time, LV_LABEL_LONG_CLIP);   // never wrap: single line
  b->timeSub = ux_label(b->timeRow, "", UX_F_CAPTION, ux_pal.text3);
  lv_obj_set_width(b->timeSub, LV_SIZE_CONTENT);
  lv_label_set_long_mode(b->timeSub, LV_LABEL_LONG_CLIP);

  lv_obj_set_user_data(bar, b);
  lv_obj_add_event_cb(bar, bar_delete_cb, LV_EVENT_DELETE, b);
  s_bars.push_back(b);
  bar_update(b, true);
  return bar;
}

void ux_titlebar_set(lv_obj_t* bar, const char* title) {
  UxBar* b = (UxBar*)lv_obj_get_user_data(bar);
  if (b) ux_marquee_set(b->title, title);
}

// ═════════════════════════════════════════════════════════════════════════════
//  toast
// ═════════════════════════════════════════════════════════════════════════════
static lv_obj_t* s_toast = nullptr;
static lv_timer_t* s_toast_timer = nullptr;

static void toast_y_cb(void* o, int32_t v) { lv_obj_set_y((lv_obj_t*)o, v); }
static void toast_del_cb(lv_anim_t* a) { lv_obj_t* o = (lv_obj_t*)a->var; if (o == s_toast) s_toast = nullptr; lv_obj_delete(o); }

static void toast_hide(lv_timer_t* t) {
  lv_timer_delete(t);
  s_toast_timer = nullptr;
  if (!s_toast) return;
  lv_anim_t an; lv_anim_init(&an);
  lv_anim_set_var(&an, s_toast);
  lv_anim_set_exec_cb(&an, toast_y_cb);
  lv_anim_set_values(&an, lv_obj_get_y(s_toast), UX_H + 4);
  lv_anim_set_duration(&an, 220);
  lv_anim_set_path_cb(&an, lv_anim_path_ease_in);
  lv_anim_set_completed_cb(&an, toast_del_cb);
  lv_anim_start(&an);
}

void ux_toast(const char* text, UxToastKind kind) {
  if (s_toast_timer) { lv_timer_delete(s_toast_timer); s_toast_timer = nullptr; }
  if (s_toast) { lv_anim_delete(s_toast, toast_y_cb); lv_obj_delete(s_toast); s_toast = nullptr; }

  lv_color_t accent = kind == UX_TOAST_OK ? ux_pal.ok : (kind == UX_TOAST_ERROR ? ux_pal.danger : ux_pal.accent);
  const char* glyph = kind == UX_TOAST_OK ? UX_I_CHECK : (kind == UX_TOAST_ERROR ? UX_I_WARN : UX_I_INFO);

  lv_obj_t* t = lv_obj_create(lv_layer_top());
  lv_obj_remove_style_all(t);
  lv_obj_set_style_bg_color(t, ux_pal.surface2, 0);
  lv_obj_set_style_bg_opa(t, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(t, LV_RADIUS_CIRCLE, 0);
  lv_obj_set_style_border_color(t, accent, 0);
  lv_obj_set_style_border_width(t, 2, 0);
  lv_obj_set_style_pad_hor(t, 22, 0);
  lv_obj_set_style_pad_ver(t, 10, 0);
  lv_obj_set_style_pad_column(t, 10, 0);
  lv_obj_set_size(t, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(t, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(t, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_remove_flag(t, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_remove_flag(t, LV_OBJ_FLAG_SCROLLABLE);
  ux_icon(t, glyph, UX_ICON_S, accent);
  lv_obj_t* l = ux_label(t, text, UX_F_SMALL, ux_pal.text);
  lv_obj_set_width(l, LV_SIZE_CONTENT);
  lv_obj_set_style_max_width(l, 300, 0);               // longer text wraps instead of overflowing
  lv_obj_update_layout(t);
  int w = lv_obj_get_width(t);
  s_toast = t;
  lv_obj_set_x(t, (UX_W - w) / 2);
  int yShown = UX_H - lv_obj_get_height(t) - 52;
  lv_obj_set_y(t, UX_H + 4);

  lv_anim_t an; lv_anim_init(&an);
  lv_anim_set_var(&an, t);
  lv_anim_set_exec_cb(&an, toast_y_cb);
  lv_anim_set_values(&an, UX_H + 4, yShown);
  lv_anim_set_duration(&an, 260);
  lv_anim_set_path_cb(&an, lv_anim_path_overshoot);
  lv_anim_start(&an);
  s_toast_timer = lv_timer_create(toast_hide, 1800, nullptr);
}

// ═════════════════════════════════════════════════════════════════════════════
//  confirmation dialog (factory reset & friends)
// ═════════════════════════════════════════════════════════════════════════════
struct UxConfirm {
  lv_obj_t* shade;
  lv_obj_t* card;
  void (*onYes)();
};
static UxConfirm* s_confirm = nullptr;

static void confirm_close(UxConfirm* c) {
  lv_obj_delete(c->card);
  lv_obj_delete(c->shade);
  delete c;
}

static void confirm_yes(void* ctx) {
  UxConfirm* c = (UxConfirm*)ctx;
  if (!c) return;
  s_confirm = nullptr;
  void (*fn)() = c->onYes;
  confirm_close(c);
  haptics.play(UxHaptic::Lock);
  if (fn) fn();
}

static void confirm_no(void* ctx) {
  UxConfirm* c = (UxConfirm*)ctx;
  if (!c) return;
  s_confirm = nullptr;
  haptics.play(UxHaptic::Back);
  confirm_close(c);
}

// Drop an open confirmation without running it (its owner screen is going away).
void ux_confirm_dismiss() {
  if (!s_confirm) return;
  UxConfirm* c = s_confirm;
  s_confirm = nullptr;
  confirm_close(c);
}

void ux_confirm(const char* title, const char* subtitle, void (*onYes)(), const char* yesText) {
  if (s_confirm) return;                          // one at a time
  UxConfirm* c = new UxConfirm();
  c->onYes = onYes;
  s_confirm = c;

  c->shade = lv_obj_create(lv_layer_top());
  lv_obj_remove_style_all(c->shade);
  lv_obj_set_size(c->shade, UX_W, UX_H);
  lv_obj_set_pos(c->shade, 0, 0);
  lv_obj_set_style_bg_color(c->shade, lv_color_black(), 0);
  lv_obj_set_style_bg_opa(c->shade, LV_OPA_90, 0);
  lv_obj_add_flag(c->shade, LV_OBJ_FLAG_CLICKABLE);
  ux_tappable(c->shade, confirm_no, c);

  // v5.8: flex column — title (wraps to 2 lines), hint, then two 52 px buttons,
  // with real gaps. The old hand-placed y offsets (24/84/118/164) overlapped as
  // soon as the title wrapped.
  const int CW = UX_W - 56;
  c->card = lv_obj_create(lv_layer_top());
  lv_obj_remove_style_all(c->card);
  lv_obj_add_style(c->card, &ux_st_card, 0);
  lv_obj_set_size(c->card, CW, LV_SIZE_CONTENT);
  lv_obj_align(c->card, LV_ALIGN_CENTER, 0, 0);
  lv_obj_remove_flag(c->card, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_flex_flow(c->card, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_flex_align(c->card, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_all(c->card, 22, 0);
  lv_obj_set_style_pad_row(c->card, 12, 0);

  lv_obj_t* t = ux_label(c->card, title, UX_F_BODY_B, ux_pal.text);
  lv_obj_set_width(t, LV_PCT(100));
  lv_label_set_long_mode(t, LV_LABEL_LONG_WRAP);
  lv_obj_set_style_text_align(t, LV_TEXT_ALIGN_CENTER, 0);
  if (subtitle && subtitle[0]) {
    lv_obj_t* st = ux_label(c->card, subtitle, UX_F_CAPTION, ux_pal.text3);
    lv_obj_set_width(st, LV_PCT(100));
    lv_label_set_long_mode(st, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(st, LV_TEXT_ALIGN_CENTER, 0);
  }

  lv_obj_t* yes = lv_obj_create(c->card);
  lv_obj_remove_style_all(yes);
  lv_obj_add_style(yes, &ux_st_pill, 0);
  lv_obj_set_size(yes, LV_PCT(100), 52);
  lv_obj_add_flag(yes, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_style_bg_color(yes, ux_pal.danger, 0);
  lv_obj_t* yl = ux_label(yes, yesText, UX_F_SMALL, ux_pal.on_accent);
  lv_obj_center(yl);
  ux_tappable(yes, confirm_yes, c);

  lv_obj_t* no = lv_obj_create(c->card);
  lv_obj_remove_style_all(no);
  lv_obj_add_style(no, &ux_st_chip, 0);
  lv_obj_set_size(no, LV_PCT(100), 48);
  lv_obj_add_flag(no, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_t* nl = ux_label(no, "Cancel", UX_F_SMALL, ux_pal.text2);
  lv_obj_center(nl);
  ux_tappable(no, confirm_no, c);
}


// ── power-off screen (v6.2) ───────────────────────────────────────────────────
// A full-screen, opaque, touch-blocking overlay shown the moment power-off starts, and
// drawn by the LVGL task right after the caller unlocks, before any slow work (vault
// lock, radio teardown) begins. The old code showed a small toast and then did the slow
// work with nothing visibly happening: the UI looked frozen, then went black.
static lv_obj_t* s_offOverlay = nullptr;
static lv_obj_t* s_busyOverlay = nullptr;

void ux_hide_power_off() {
  if (s_offOverlay) { lv_obj_delete(s_offOverlay); s_offOverlay = nullptr; }
}

void ux_show_power_off(const char* caption) {
  ux_hide_power_off();
  lv_obj_t* top = lv_layer_top();
  lv_obj_t* o = lv_obj_create(top);
  s_offOverlay = o;
  lv_obj_remove_style_all(o);
  lv_obj_set_size(o, UX_W, UX_H);
  lv_obj_set_pos(o, 0, 0);
  lv_obj_set_style_bg_color(o, lv_color_black(), 0);
  lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
  lv_obj_add_flag(o, LV_OBJ_FLAG_CLICKABLE);           // swallow touches
  lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_flex_flow(o, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_flex_align(o, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_row(o, 14, 0);
  ux_icon(o, UX_I_POWER, UX_ICON_L, ux_pal.accent);
  lv_obj_t* t = ux_label(o, "Powering off", UX_F_BODY_B, lv_color_white());
  lv_obj_set_style_text_align(t, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_t* c = ux_label(o, caption ? caption : "", UX_F_CAPTION, ux_pal.text3);
  lv_obj_set_style_text_align(c, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_move_foreground(o);
  // No lv_refr_now() here: this runs on the MAIN task, LVGL is not meant to render from a second
  // task. ux_port_unlock() wakes the LVGL task, which draws it within one frame; callers delay().
}


// ── busy overlay (v6.3) ───────────────────────────────────────────────────────
// AP / Dashboard start can take several seconds (BLE stack shutdown, SoftAP, key
// generation) on the main loop. With no feedback that looks exactly like a freeze.
// This puts a "Starting ..." card on screen at once and renders it immediately.
void ux_busy_hide() {
  if (s_busyOverlay) { lv_obj_delete(s_busyOverlay); s_busyOverlay = nullptr; }
}

void ux_busy_show(const char* glyph, const char* text) {
  ux_busy_hide();
  lv_obj_t* o = lv_obj_create(lv_layer_top());
  s_busyOverlay = o;
  lv_obj_remove_style_all(o);
  lv_obj_set_size(o, UX_W, UX_H);
  lv_obj_set_pos(o, 0, 0);
  lv_obj_set_style_bg_color(o, lv_color_black(), 0);
  lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
  lv_obj_add_flag(o, LV_OBJ_FLAG_CLICKABLE);           // swallow touches while switching
  lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_flex_flow(o, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_flex_align(o, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_row(o, 14, 0);
  ux_icon(o, glyph, UX_ICON_L, ux_pal.accent);
  lv_obj_t* t = ux_label(o, text, UX_F_BODY_B, lv_color_white());
  lv_obj_set_style_text_align(t, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_t* c = ux_label(o, "One moment...", UX_F_CAPTION, ux_pal.text3);
  lv_obj_set_style_text_align(c, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_move_foreground(o);
  // (rendered by the LVGL task after the caller unlocks; callers delay() ~150 ms)
}
