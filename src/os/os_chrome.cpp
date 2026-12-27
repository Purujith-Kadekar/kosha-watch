#include "os/os_chrome.h"
#include "os/os_apphost.h"
#include "os/os_port.h"
#include "os/ventuno_link.h"
#include "ux_widgets.h"

bool ux_panel_is_open();

namespace {
lv_obj_t* dot = nullptr;
int shown = -1;                                   // -1 hidden, else OsLinkState
}

lv_obj_t* os_chrome_link_dot() { return dot; }

void os_chrome_update() {
  int want = (OsAppHost::foreground() >= 0 && !ux_panel_is_open()) ? (int)ventunoLink.state() : -1;
  if (want == shown) return;
  shown = want;
  if (!dot) {
    dot = lv_obj_create(lv_layer_top()); lv_obj_remove_style_all(dot);
    lv_obj_set_size(dot, 10, 10); lv_obj_set_pos(dot, UX_W / 2 - 5, 3);
    lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_remove_flag(dot, (lv_obj_flag_t)(LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE));
    os_overlay_mark_system(dot);
  }
  if (want < 0) { lv_obj_add_flag(dot, LV_OBJ_FLAG_HIDDEN); return; }
  lv_obj_remove_flag(dot, LV_OBJ_FLAG_HIDDEN);
  OsLinkState s = (OsLinkState)want;
  bool off = s == OsLinkState::Off;
  lv_color_t c = s == OsLinkState::Idle ? ux_pal.ok
               : (s == OsLinkState::Syncing || s == OsLinkState::Uploading) ? ux_pal.accent : ux_pal.text3;
  lv_obj_set_style_bg_color(dot, c, 0);
  lv_obj_set_style_bg_opa(dot, off ? LV_OPA_TRANSP : LV_OPA_COVER, 0);
  lv_obj_set_style_border_color(dot, c, 0);
  lv_obj_set_style_border_width(dot, off ? 2 : 0, 0);
}

void os_overlay_mark_system(lv_obj_t* o) { if (o) lv_obj_add_flag(o, OS_OVERLAY_SYSTEM); }
void os_overlay_mark_system_top() {
  lv_obj_t* top = lv_layer_top();
  uint32_t n = lv_obj_get_child_count(top);
  if (n) os_overlay_mark_system(lv_obj_get_child(top, n - 1));
}
void os_overlays_baseline() {
  lv_obj_t* top = lv_layer_top();
  for (uint32_t i = 0; i < lv_obj_get_child_count(top); i++) os_overlay_mark_system(lv_obj_get_child(top, i));
}

// The dialogs live in ux_widgets / ux_settings and keep private pointers to their objects, so deleting them from here
// would leave those dangling. Both cancel on a backdrop tap (ux_tappable acts on RELEASED), so tap them: their own
// cleanup runs, including the PIN wipe. Whatever has no handler (a toast) is only hidden; it deletes itself.
void os_overlays_dismiss_app() {
  lv_obj_t* top = lv_layer_top();
  uint32_t t = os_millis();
  // two synthetic touches clear the "this touch only caught a gliding list" state, which would swallow the tap
  for (int i = 0; i < 2; i++) { ux_scroll_touch_feed(0, 0, true, t); ux_scroll_touch_feed(0, 0, false, t); }
  lv_obj_t* tried[8]; int nt = 0;
  while (nt < 8) {
    lv_obj_t* hit = nullptr;
    for (uint32_t i = 0; i < lv_obj_get_child_count(top) && !hit; i++) {
      lv_obj_t* c = lv_obj_get_child(top, i);
      if (lv_obj_has_flag(c, OS_OVERLAY_SYSTEM) || lv_obj_has_flag(c, LV_OBJ_FLAG_HIDDEN)) continue;
      if (!lv_obj_has_flag(c, LV_OBJ_FLAG_CLICKABLE) || !lv_obj_get_event_count(c)) continue;
      bool seen = false; for (int k = 0; k < nt; k++) seen |= tried[k] == c;
      if (!seen) hit = c;
    }
    if (!hit) break;
    tried[nt++] = hit;
    lv_obj_send_event(hit, LV_EVENT_PRESSED, nullptr);
    lv_obj_send_event(hit, LV_EVENT_RELEASED, nullptr);
  }
  for (uint32_t i = 0; i < lv_obj_get_child_count(top); i++) {
    lv_obj_t* c = lv_obj_get_child(top, i);
    if (!lv_obj_has_flag(c, OS_OVERLAY_SYSTEM)) lv_obj_add_flag(c, LV_OBJ_FLAG_HIDDEN);
  }
}
