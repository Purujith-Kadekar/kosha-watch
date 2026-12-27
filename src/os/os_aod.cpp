// Always-on display. See os/os_aod.h.
#include "os/os_aod.h"
#include "os/shell.h"
#include "os/face_pack.h"
#include "os/os_storage.h"
#include "os/os_port.h"
#include "ux_widgets.h"
#include "os/os_chrome.h"
#include "ux_backend.h"
#if OS_DEVICE
#include "board_config.h"
#else
#define PANEL_BRIGHTNESS  0xBE
#endif
#include <math.h>
#include <stdio.h>

namespace {
// Dial geometry and widths must equal shell_face.cpp (ticks_draw, draw_hm, FaceEl::Hands); the harness checks it.
const int HOUR_W = 13, MIN_W = 9, TAIL = 16;
const uint32_t AOD_HAND = 0xE8E8E8, AOD_TICK_BIG = 0xC0C0C0, AOD_TICK = 0x909090, AOD_PIN = 0xB0B0B0;
int s_bright = -1;                                  // cached: flash is not read on every screen-off
// Burn-in: one step per minute. Small enough that the full face can carry the same offset.
const int8_t SHIFT[8][2] = {{0, 0}, {2, 1}, {1, 3}, {-1, 2}, {-2, 0}, {-1, -2}, {1, -3}, {2, -1}};

enum class St : uint8_t { Off, Entering, Steady, Exiting };
struct Dial { int cx, cy, hr, tr, tx, ty; uint32_t hand, pin, bg, tickBig, tick; };

OsAodHooks s_hooks = {};
St s_st = St::Off;
lv_obj_t* s_obj = nullptr;
lv_timer_t* s_timer = nullptr;
Dial s_dial;
bool s_solid = false, s_invOff = false;
int s_q = 0;                         // 0 = full UI ... 255 = AOD
int s_q0 = 0, s_q1 = 0;              // running animation
int s_b0 = 0, s_b1 = 0, s_bNow = -1;
int s_hour = -1, s_min = -1;
uint8_t s_shift = 0;                 // kept across sessions: the face stays where the AOD left it
char s_animKey;

void allow_invalidation(bool on) {
  if (on == !s_invOff) return;
  lv_display_enable_invalidation(lv_obj_get_display(s_obj), on);
  s_invOff = !on;
}

void brightness(int b) {
  if (b == s_bNow) return;
  s_bNow = b;
  if (s_hooks.setBrightness) s_hooks.setBrightness((uint8_t)b);
}

// ── geometry from the selected face ───────────────────────────────────────────
bool dial_from(const FaceDef& f, Dial& d) {
  const FaceElement *h = nullptr, *t = nullptr;
  for (int i = 0; i < f.count; i++) {
    if (f.el[i].kind == FaceEl::Hands) h = &f.el[i];
    if (f.el[i].kind == FaceEl::Ticks) t = &f.el[i];
  }
  if (!h) return false;
  d.cx = h->x; d.cy = h->y; d.hr = h->radius; d.hand = h->color; d.pin = h->color2; d.bg = f.bg;
  d.tx = t ? t->x : h->x; d.ty = t ? t->y : h->y; d.tr = t ? t->radius : h->radius;
  d.tickBig = t ? t->color : h->color; d.tick = t ? t->color2 : 0x6C6C70;
  return true;
}

void load_dial() {
  const int sel = os_face_selected();
  bool ok = false;
  if (sel == 100) {                                    // SD face pack, same lookup as shell_face.cpp
    char name[24] = {0}; os_kv_get("os", "facepk", name, sizeof name - 1);
    char rel[96]; snprintf(rel, sizeof rel, "@sd/FACES/%s/face.json", name);
    char* buf = (char*)os_alloc_bulk(FACE_MAX_JSON + 1);
    int n = buf ? os_fs_read(rel, buf, FACE_MAX_JSON) : -1;
    FaceDef* f = new FaceDef(); char why[32];
    ok = n > 0 && face_parse(buf, (size_t)n, f, why, sizeof why) && dial_from(*f, s_dial);
    delete f; os_free_bulk(buf);
  } else if (sel >= 0 && sel < face_builtin_count()) {
    ok = dial_from(face_builtin(sel), s_dial);
  }
  if (!ok) dial_from(face_builtin(0), s_dial);         // digital face: the AOD is still the analog dial
}

// ── drawing ───────────────────────────────────────────────────────────────────
void line(lv_layer_t* layer, float x1, float y1, float x2, float y2, int w, lv_color_t col, lv_opa_t opa, bool round) {
  lv_draw_line_dsc_t d; lv_draw_line_dsc_init(&d);
  d.color = col; d.width = w; d.opa = opa; d.round_start = d.round_end = round;
  d.p1.x = x1; d.p1.y = y1; d.p2.x = x2; d.p2.y = y2;
  lv_draw_line(layer, &d);
}
void disc(lv_layer_t* layer, int cx, int cy, int r, lv_color_t col, lv_opa_t opa) {
  lv_draw_rect_dsc_t d; lv_draw_rect_dsc_init(&d);
  d.bg_color = col; d.bg_opa = opa; d.radius = r;
  lv_area_t a = {cx - r, cy - r, cx + r - 1, cy + r - 1};
  lv_draw_rect(layer, &d, &a);
}
lv_color_t mixq(uint32_t aod, uint32_t full) { return lv_color_mix(lv_color_hex(aod), lv_color_hex(full), (uint8_t)s_q); }

void draw_cb(lv_event_t* e) {
  lv_layer_t* layer = lv_event_get_layer(e);
  if (s_q > 0) {                                       // the veil: complications fade out under it / in from it
    lv_draw_rect_dsc_t v; lv_draw_rect_dsc_init(&v);
    v.bg_color = lv_color_black(); v.bg_opa = (lv_opa_t)s_q;
    lv_area_t a; lv_obj_get_coords(s_obj, &a);
    lv_draw_rect(layer, &v, &a);
  }
  const lv_opa_t opa = s_solid ? LV_OPA_COVER : (lv_opa_t)s_q;
  if (opa == 0) return;
  int dx = SHIFT[s_shift][0], dy = SHIFT[s_shift][1];
  if (!s_hooks.setFaceShift) { dx = dx * s_q / 255; dy = dy * s_q / 255; }   // face cannot follow: glide instead of jump

  const float PI_F = 3.14159265f;
  for (int i = 0; i < 60; i++) {
    const bool big = i % 5 == 0;
    const float ang = i * 6 * PI_F / 180.0f, r0 = (float)s_dial.tr, r1 = r0 - (big ? 24 : 11);
    const float cx = (float)(s_dial.tx + dx), cy = (float)(s_dial.ty + dy);
    line(layer, cx + sinf(ang) * r0, cy - cosf(ang) * r0, cx + sinf(ang) * r1, cy - cosf(ang) * r1, big ? 5 : 2,
         mixq(big ? AOD_TICK_BIG : AOD_TICK, big ? s_dial.tickBig : s_dial.tick), opa, false);
  }
  if (s_min < 0) return;                               // clock not set: no hands rather than a wrong time
  const int cx = s_dial.cx + dx, cy = s_dial.cy + dy;
  // whole-minute positions: the AOD redraws once a minute and the full face must agree with it
  const float deg[2] = {(s_hour % 12) * 30 + s_min * 0.5f, s_min * 6.0f};
  const float len[2] = {s_dial.hr * 0.50f, s_dial.hr * 0.80f};
  const int wid[2] = {HOUR_W, MIN_W};
  for (int k = 0; k < 2; k++) {
    const float a = deg[k] * PI_F / 180.0f;            // floorf: the same pixel snapping as shell_face's lv_line
    line(layer, floorf(cx - sinf(a) * TAIL), floorf(cy + cosf(a) * TAIL),
         floorf(cx + sinf(a) * len[k]), floorf(cy - cosf(a) * len[k]), wid[k], mixq(AOD_HAND, s_dial.hand), opa, true);
  }
  if (s_st == St::Exiting && s_solid) {                // the AOD has no second hand: draw the face's one over the veil,
    const float d2 = os_face_probe_second_deg();       // so it is there and moving from the first frame
    if (d2 >= 0) { const float a = d2 * PI_F / 180.0f;
      line(layer, floorf(cx - sinf(a) * 36), floorf(cy + cosf(a) * 36), floorf(cx + sinf(a) * s_dial.hr * 0.925f), floorf(cy - cosf(a) * s_dial.hr * 0.925f), 3, lv_color_hex(s_dial.pin), LV_OPA_COVER, true); }
  }
  disc(layer, cx, cy, 8, mixq(AOD_PIN, s_dial.pin), opa);
  disc(layer, cx, cy, 3, lv_color_hex(s_dial.bg), opa);
}

bool read_time() {                   // true if the displayed minute changed
  UxClock c = ux_backend().now();
  const int h = c.valid ? c.hour : -1, m = c.valid ? c.minute : -1;
  if (h == s_hour && m == s_min) return false;
  s_hour = h; s_min = m;
  return true;
}

// ── transition ────────────────────────────────────────────────────────────────
void destroy() {
  if (!s_obj) return;
  lv_anim_delete(&s_animKey, nullptr);
  const bool wasOff = s_invOff;
  allow_invalidation(true);
  if (s_timer) { lv_timer_delete(s_timer); s_timer = nullptr; }
  lv_obj_delete(s_obj); s_obj = nullptr;
  if (wasOff) lv_obj_invalidate(lv_screen_active());
  s_st = St::Off; s_q = 0;
  for (lv_indev_t* in = lv_indev_get_next(nullptr); in; in = lv_indev_get_next(in)) lv_indev_wait_release(in);   // the waking finger clicks nothing
}

void anim_exec(void*, int32_t v) {
  s_q = v;
  if (s_q1 != s_q0) brightness(s_b0 + (s_b1 - s_b0) * (v - s_q0) / (s_q1 - s_q0));
  lv_obj_invalidate(s_obj);
}
void anim_done(lv_anim_t*) {
  brightness(s_b1);
  if (s_st == St::Entering) {
    s_st = St::Steady;
    lv_obj_invalidate(s_obj);          // queue the final frame, then stop listening to the UI underneath
    allow_invalidation(false);
  } else if (s_st == St::Exiting) {
    destroy();
  }
}
void run(int q1, int b1) {
  lv_anim_delete(&s_animKey, nullptr);
  s_q0 = s_q; s_q1 = q1; s_b0 = s_bNow < 0 ? b1 : s_bNow; s_b1 = b1;
  lv_anim_t a; lv_anim_init(&a);
  lv_anim_set_var(&a, &s_animKey);
  lv_anim_set_custom_exec_cb(&a, [](lv_anim_t* an, int32_t v) { anim_exec(an->var, v); });
  lv_anim_set_values(&a, s_q0, s_q1);
  lv_anim_set_duration(&a, (uint32_t)(OS_AOD_TRANSITION_MS * (s_q1 > s_q0 ? s_q1 - s_q0 : s_q0 - s_q1) / 255));
  lv_anim_set_path_cb(&a, lv_anim_path_ease_in_out);
  lv_anim_set_completed_cb(&a, anim_done);
  lv_anim_start(&a);
}
void timer_cb(lv_timer_t*) { os_aod_minute_tick(); }
}   // namespace

void os_aod_set_hooks(const OsAodHooks& h) { s_hooks = h; }
bool os_aod_active() { return s_st != St::Off; }
bool os_aod_steady() { return s_st == St::Steady; }

static int aodClamp(int v) { return v < OS_AOD_BRIGHT_MIN ? OS_AOD_BRIGHT_MIN : v > OS_AOD_BRIGHT_MAX ? OS_AOD_BRIGHT_MAX : v; }
uint8_t os_aod_brightness() {
  if (s_bright < 0) s_bright = aodClamp((int)os_kv_get_u32("os", "aodv", OS_AOD_BRIGHT_DEFAULT));
  return (uint8_t)s_bright;
}
void os_aod_set_brightness(int level) {
  s_bright = aodClamp(level);
  os_kv_set_u32("os", "aodv", (uint32_t)s_bright);
}
void os_aod_preview_brightness(int level) { if (s_hooks.setBrightness) s_hooks.setBrightness((uint8_t)aodClamp(level)); }

void os_aod_enter() {
  if (s_st == St::Entering || s_st == St::Steady) return;
  if (s_st == St::Off) {
    s_bNow = s_hooks.panelBrightness ? s_hooks.panelBrightness() : PANEL_BRIGHTNESS;
    load_dial();
    s_solid = s_hooks.dialShowing && s_hooks.dialShowing();
    s_q = 0; s_hour = s_min = -1; read_time();
    if (s_hooks.setFaceShift) s_hooks.setFaceShift(SHIFT[s_shift][0], SHIFT[s_shift][1]);
    s_obj = ux_plain(lv_layer_top(), 0, 0, UX_W, UX_H);
    os_overlay_mark_system(s_obj);                      // locking the watch must not dismiss it
    lv_obj_add_flag(s_obj, LV_OBJ_FLAG_CLICKABLE);      // nothing underneath can be pressed
    lv_obj_add_event_cb(s_obj, draw_cb, LV_EVENT_DRAW_MAIN, nullptr);
    s_timer = lv_timer_create(timer_cb, 1000, nullptr);
  }
  s_st = St::Entering;
  run(255, os_aod_brightness());
}

void os_aod_exit_animated() {
  if (s_st == St::Off || s_st == St::Exiting) return;
  if (s_st == St::Steady) {
    allow_invalidation(true);
    read_time();
    lv_obj_invalidate(lv_screen_active());              // nothing under the veil was redrawn while steady
    lv_obj_invalidate(s_obj);
  }
  s_st = St::Exiting;
  os_face_wake();                                      // resync the hands now, not at the face's next timer
  run(0, s_hooks.userBrightness ? s_hooks.userBrightness() : PANEL_BRIGHTNESS);
}

void os_aod_minute_tick() {
  if (s_st == St::Off || !read_time()) return;
  if (s_st == St::Steady) {
    allow_invalidation(true);
    s_shift = (uint8_t)((s_shift + 1) % 8);
    if (s_hooks.setFaceShift) s_hooks.setFaceShift(SHIFT[s_shift][0], SHIFT[s_shift][1]);
    lv_obj_invalidate(s_obj);
    allow_invalidation(false);
  } else {
    lv_obj_invalidate(s_obj);
  }
}

void os_aod_cancel() { destroy(); }

void os_idle_shift(bool on, uint32_t nowMs) {
  static bool s_on = false;
  static uint32_t s_at = 0;
  static uint8_t s_step = 0;
  if (!on && !s_on) return;
  if (on && s_on && (uint32_t)(nowMs - s_at) < 60000) return;
  if (on) { s_step = (uint8_t)(s_step % 7 + 1); s_at = nowMs; }     // 1..7: SHIFT[0] is "no shift"
  s_on = on;
  const int dx = on ? SHIFT[s_step][0] * 2 : 0, dy = on ? SHIFT[s_step][1] * 2 : 0;
  lv_obj_t* scr = lv_screen_active();                               // ux_nav moves pages with x/y, so translate is free
  for (uint32_t i = 0; i < lv_obj_get_child_count(scr); i++) {
    lv_obj_t* c = lv_obj_get_child(scr, i);
    lv_obj_set_style_translate_x(c, dx, 0);
    lv_obj_set_style_translate_y(c, dy, 0);
  }
}
