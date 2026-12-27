// PIN pad: scrambled keypad, auto-submit at OS_CFG_PIN_LEN digits (no OK key), shake on wrong, live lockout countdown.
#include "os/shell.h"
#include "os/os_security.h"
#include "os/os_unlock.h"
#include "os/os_port.h"
#include "os/os_util.h"
#include "ux_widgets.h"
#include "ux_nav.h"
#include "os/os_hardware.h"
#include <string.h>
#include <stdio.h>

namespace {
const int KEY_W = 104, KEY_H = 56, KEY_GAP = 12;
const int PAD_X = (UX_W - 3 * KEY_W - 2 * KEY_GAP) / 2, PAD_Y = 226;
struct Pad {
  PinPadMode mode; PinPadDone done; void* ctx;
  char pin[16]; char first[16]; int len; int n; int stage; bool busy; bool lockShown; uint32_t gen;
  uint8_t digit[10];
  lv_obj_t *page, *title, *dotsBox, *hint, *dots[15];
  lv_timer_t* tick;
};
Pad* g_pad = nullptr;
bool is_set(const Pad* p) { return p->mode == PinPadMode::SetNew || p->mode == PinPadMode::SetRecovery; }
OsSecurity& store(const Pad* p) { return p->mode == PinPadMode::Recovery ? osRecovery : osSecurity; }

void draw_dots(Pad* p, lv_color_t on) {
  for (int i = 0; i < p->n; i++) {
    bool f = i < p->len;
    lv_obj_set_style_bg_opa(p->dots[i], f ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
    lv_obj_set_style_bg_color(p->dots[i], on, 0);
    lv_obj_set_style_border_color(p->dots[i], f ? on : ux_pal.text3, 0);
  }
}
void set_hint(Pad* p, const char* t, lv_color_t c) { lv_label_set_text(p->hint, t); lv_obj_set_style_text_color(p->hint, c, 0); }
void clear(Pad* p) { os_secure_zero(p->pin, sizeof p->pin); p->len = 0; draw_dots(p, ux_pal.text); }

void shake(Pad* p) {
  lv_anim_t a; lv_anim_init(&a); lv_anim_set_var(&a, p->dotsBox);
  lv_anim_set_exec_cb(&a, [](void* o, int32_t v) { lv_obj_set_style_translate_x((lv_obj_t*)o, v, 0); });
  lv_anim_set_values(&a, -16, 0); lv_anim_set_duration(&a, 320); lv_anim_set_path_cb(&a, lv_anim_path_bounce);
  lv_anim_start(&a);
}
void fmt_lock(char* out, size_t n, uint32_t ms) { uint32_t s = (ms + 999) / 1000; if (s >= 3600) snprintf(out, n, "Locked %u:%02u:%02u", s / 3600, s % 3600 / 60, s % 60); else snprintf(out, n, "Locked %u:%02u", s / 60, s % 60); }

void fail(Pad* p, const char* msg) {
  ux_backend().beep(UxBeep::Error); os_haptic(OsHaptic::Error);
  shake(p); clear(p); set_hint(p, msg, ux_pal.danger);
}

void submit(Pad* p) {
  const bool code = p->mode == PinPadMode::SetRecovery;
  if (is_set(p)) {
    if (p->stage == 0) {
      memcpy(p->first, p->pin, sizeof p->first); clear(p); p->stage = 1;
      lv_label_set_text(p->title, code ? "Confirm code" : "Confirm PIN"); set_hint(p, "Enter it once more", ux_pal.text3); return;
    }
    if (strcmp(p->first, p->pin) != 0) { p->stage = 0; os_secure_zero(p->first, sizeof p->first); lv_label_set_text(p->title, code ? "Recovery code" : "New PIN"); fail(p, code ? "Codes did not match" : "PINs did not match"); return; }
    ux_backend().beep(UxBeep::Ok); os_haptic(OsHaptic::Ok);
    PinPadDone d = p->done; void* c = p->ctx; char pin[16]; memcpy(pin, p->pin, sizeof pin);
    p->busy = true; d(true, pin, c); os_secure_zero(pin, sizeof pin); return;
  }
  OsPinResult r = p->mode == PinPadMode::Unlock ? unlockChain.submitPin(p->pin)
                : p->mode == PinPadMode::Recovery ? unlockChain.submitRecovery(p->pin) : osSecurity.verify(p->pin);
  if (r.status == OsPinStatus::Ok) {
    if (unlockChain.step() != OsUnlockStep::Voice) ux_backend().beep(UxBeep::Ok);   // the mic is already open: stay quiet
    os_haptic(OsHaptic::Ok);
    PinPadDone d = p->done; void* c = p->ctx; char pin[16]; memcpy(pin, p->pin, sizeof pin);
    p->busy = true; d(true, pin, c); os_secure_zero(pin, sizeof pin); return;
  }
  char m[48];
  if (r.status == OsPinStatus::Wrong) { if (r.lockMs) fmt_lock(m, sizeof m, r.lockMs); else snprintf(m, sizeof m, p->mode == PinPadMode::Recovery ? "Wrong code (%d)" : "Wrong PIN (%d)", r.fails); }
  else if (r.status == OsPinStatus::Locked) fmt_lock(m, sizeof m, r.lockMs);
  else if (r.status == OsPinStatus::StorageError) snprintf(m, sizeof m, "Storage error");
  else snprintf(m, sizeof m, "Try again");
  fail(p, m);
}

void key_action(void* ctx) {
  Pad* p = g_pad; if (!p || p->busy) return;
  intptr_t slot = (intptr_t)ctx;
  if (slot == 10) { if (p->len) p->pin[--p->len] = 0; draw_dots(p, ux_pal.text); os_haptic(OsHaptic::Tick); return; }
  if (slot == 11) { PinPadDone d = p->done; void* c = p->ctx; p->busy = true; d(false, "", c); return; }
  if (!is_set(p) && store(p).lockoutRemainingMs() > 0) { ux_backend().beep(UxBeep::Error); os_haptic(OsHaptic::Error); return; }
  if (p->len < p->n) { p->pin[p->len++] = (char)('0' + p->digit[slot]); p->pin[p->len] = 0; }
  ux_backend().beep(UxBeep::Tick); os_haptic(OsHaptic::Tick);
  draw_dots(p, ux_pal.text);
  if (p->len == 1 && !is_set(p)) set_hint(p, "", ux_pal.text3);
  if (p->len == p->n) submit(p);
}

void tick_cb(lv_timer_t* t) {
  Pad* p = (Pad*)lv_timer_get_user_data(t);
  if (is_set(p)) return;
  uint32_t ms = store(p).lockoutRemainingMs();
  if (ms) { char m[40]; fmt_lock(m, sizeof m, ms); set_hint(p, m, ux_pal.warn); p->lockShown = true; }
  else if (p->lockShown) { set_hint(p, "", ux_pal.text3); p->lockShown = false; }
}

lv_obj_t* make_key(lv_obj_t* parent, int col, int row, const char* text, const lv_font_t* f, intptr_t slot) {
  lv_obj_t* k = lv_obj_create(parent);
  lv_obj_remove_style_all(k);
  lv_obj_add_style(k, &ux_st_key, 0); lv_obj_add_style(k, &ux_st_key_pr, LV_STATE_PRESSED);
  lv_obj_set_size(k, KEY_W, KEY_H); lv_obj_set_pos(k, PAD_X + col * (KEY_W + KEY_GAP), PAD_Y + row * (KEY_H + KEY_GAP));
  lv_obj_remove_flag(k, LV_OBJ_FLAG_SCROLLABLE); lv_obj_add_flag(k, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_t* l = lv_label_create(k); lv_label_set_text(l, text); lv_obj_set_style_text_font(l, f, 0); lv_obj_center(l);
  ux_tappable(k, key_action, (void*)slot);
  return k;
}
void del_cb(lv_event_t* e) {
  Pad* p = (Pad*)lv_event_get_user_data(e);
  if (p->tick) lv_timer_delete(p->tick);
  os_secure_zero(p->pin, sizeof p->pin); os_secure_zero(p->first, sizeof p->first);
  if (g_pad == p) g_pad = nullptr;
  // leaving the recovery pad (cross, back swipe) cancels the unlock attempt
  if (p->mode == PinPadMode::Recovery && unlockChain.generation() == p->gen && unlockChain.step() == OsUnlockStep::Recovery) unlockChain.abort();
  delete p;
}
}

lv_obj_t* os_pinpad_page(PinPadMode mode, const char* title, PinPadDone done, void* ctx) {
  Pad* p = new Pad(); memset(p, 0, sizeof *p);
  p->mode = mode; p->done = done; p->ctx = ctx; g_pad = p;
  p->n = (mode == PinPadMode::Recovery || mode == PinPadMode::SetRecovery) ? OS_CFG_RECOVERY_LEN : OS_CFG_PIN_LEN;
  p->gen = unlockChain.generation();
  p->page = ux_nav_new_page();
  uint8_t r[10]; os_random_bytes(r, 10);
  for (int i = 0; i < 10; i++) p->digit[i] = (uint8_t)i;
  for (int i = 9; i > 0; i--) { int j = r[i] % (i + 1); uint8_t t = p->digit[i]; p->digit[i] = p->digit[j]; p->digit[j] = t; }   // all ten digits scramble
  p->title = ux_label(p->page, title, UX_F_HEAD, ux_pal.text);
  lv_obj_set_width(p->title, UX_W); lv_obj_set_style_text_align(p->title, LV_TEXT_ALIGN_CENTER, 0); lv_obj_set_pos(p->title, 0, 64);
  p->dotsBox = ux_plain(p->page, 0, 130, UX_W, 24);
  lv_obj_set_flex_flow(p->dotsBox, LV_FLEX_FLOW_ROW); lv_obj_set_flex_align(p->dotsBox, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(p->dotsBox, p->n > 8 ? 8 : 16, 0);
  for (int i = 0; i < p->n; i++) {
    lv_obj_t* d = lv_obj_create(p->dotsBox); lv_obj_remove_style_all(d); lv_obj_set_size(d, 18, 18);
    lv_obj_set_style_radius(d, LV_RADIUS_CIRCLE, 0); lv_obj_set_style_border_width(d, 2, 0); lv_obj_remove_flag(d, LV_OBJ_FLAG_CLICKABLE); p->dots[i] = d;
  }
  p->hint = ux_label(p->page, "", UX_F_SMALL, ux_pal.text3);
  lv_obj_set_size(p->hint, UX_W, lv_font_get_line_height(UX_F_SMALL)); lv_obj_set_style_text_align(p->hint, LV_TEXT_ALIGN_CENTER, 0);
  lv_label_set_long_mode(p->hint, LV_LABEL_LONG_DOT); lv_obj_set_pos(p->hint, 0, 176);
  char one[2] = {0, 0};
  for (int s = 0; s < 9; s++) { one[0] = (char)('0' + p->digit[s]); make_key(p->page, s % 3, s / 3, one, UX_F_KEYPAD, s); }
  one[0] = (char)('0' + p->digit[9]); make_key(p->page, 1, 3, one, UX_F_KEYPAD, 9);
  lv_obj_t* bk = make_key(p->page, 0, 3, UX_I_BACKSPACE, UX_ICON_M, 10); lv_obj_set_style_text_color(lv_obj_get_child(bk, 0), ux_pal.text2, 0);
  lv_obj_t* cx = make_key(p->page, 2, 3, UX_I_XMARK, UX_ICON_M, 11); lv_obj_set_style_text_color(lv_obj_get_child(cx, 0), ux_pal.text2, 0);
  draw_dots(p, ux_pal.text);
  if (mode == PinPadMode::SetNew) set_hint(p, "Choose a PIN you will remember", ux_pal.text3);
  if (mode == PinPadMode::SetRecovery) set_hint(p, "Write it down and keep it safe", ux_pal.text3);
  p->tick = lv_timer_create(tick_cb, 400, p);
  lv_obj_add_event_cb(p->page, del_cb, LV_EVENT_DELETE, p);
  return p->page;
}

// test probe: which keypad slot currently shows `digit` (slots 0..8 = 3x3 grid, 9 = bottom-middle), -1 if no pad is open
int os_pinpad_slot_of(int digit) { if (!g_pad) return -1; for (int i = 0; i < 10; i++) if (g_pad->digit[i] == digit) return i; return -1; }
