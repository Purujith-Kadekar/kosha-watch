// Vault controls are reachable only inside the unlocked Vault app. Real shell + apps, mock backend.
// Built by ui_gate.sh on top of the os_harness objects.
#include "lvgl.h"
#include "ux_theme.h"
#include "ux_backend.h"
#include "ux_screens.h"
#include "ux_nav.h"
#include "ux_widgets.h"
#include "ap_mode_manager.h"
#include "os/shell.h"
#include "os/os_security.h"
#include "os/os_storage.h"
#include "os/os_events.h"
#include "os/os_time.h"
#include "os/face_pack.h"
#include "os/os_timers.h"
#include "os/task_mirror.h"
#include "os/widget_store.h"
#include "os/os_apphost.h"
#include "board_sim.h"
#include "os/os_port.h"
#include "haptic_manager.h"
#include <vector>
#include <string>
#include <string.h>
#include <stdio.h>
#include <functional>
#include <stdlib.h>
#include <unistd.h>
extern int os_pinpad_slot_of(int digit);
void os_lock_device(bool animate);
#include "harness_core.inc"
#include "mock_backend.inc"

static int g_ok = 0, g_bad = 0;
#define EXPECT(c, msg) do { if (c) g_ok++; else { g_bad++; printf("  FAIL  %s\n", msg); } } while (0)

static lv_obj_t* find_text(const char* text) {
  std::function<lv_obj_t*(lv_obj_t*)> rec = [&](lv_obj_t* root) -> lv_obj_t* {
    for (uint32_t i = 0; i < lv_obj_get_child_count(root); i++) {
      lv_obj_t* c = lv_obj_get_child(root, i);
      if (lv_obj_has_flag(c, LV_OBJ_FLAG_HIDDEN)) continue;
      if (lv_obj_check_type(c, &lv_label_class) && !strcmp(lv_label_get_text(c), text)) return c;
      if (lv_obj_t* r = rec(c)) return r;
    }
    return nullptr;
  };
  if (lv_obj_t* r = rec(lv_screen_active())) return r;
  return rec(lv_layer_top());
}
static void click(const char* text) {          // click the row/button that carries this label
  lv_obj_t* o = find_text(text);
  while (o && !lv_obj_has_flag(o, LV_OBJ_FLAG_CLICKABLE)) o = lv_obj_get_parent(o);
  if (!o) { printf("  (no '%s')\n", text); g_bad++; return; }
  lv_obj_scroll_to_view_recursive(o, LV_ANIM_OFF); step(100);
  lv_area_t a; lv_obj_get_coords(o, &a);
  tap((a.x1 + a.x2) / 2, (a.y1 + a.y2) / 2); step(700);
}
static void pad(const char* pin) {
  for (const char* c = pin; *c; c++) { int s = os_pinpad_slot_of(*c - '0'); int col = s <= 8 ? s % 3 : 1, row = s <= 8 ? s / 3 : 3; tap(37 + col * 116 + 52, 226 + row * 68 + 28); step(60); }
  step(400);
}
static void vault_pin(const char* pin) {
  for (const char* c = pin; *c; c++) { int s = ux_lock_slot_of(*c - '0'); int col = s <= 8 ? s % 3 : 1, row = s <= 8 ? s / 3 : 3; tap(27 + col * 116 + 52, 240 + row * 68 + 28); }
  tap(27 + 2 * 116 + 52, 240 + 3 * 68 + 28); step(700);
}
static void launch(const char* id) { OsAppHost::launch(OsAppHost::find(id)); step(600); }

int main() {
  system("rm -rf /tmp/osfs_gate && mkdir -p /tmp/osfs_gate/lfs /tmp/osfs_gate/sd shots");
  os_fs_set_root("/tmp/osfs_gate/lfs"); os_fs_set_sd_root("/tmp/osfs_gate/sd");
  lv_init(); lv_tick_set_cb(tick_cb);
  g_disp = lv_display_create(UX_W, UX_H);
  static uint8_t b1[UX_W * 40 * 2], b2[UX_W * 40 * 2];
  lv_display_set_buffers(g_disp, b1, b2, sizeof(b1), LV_DISPLAY_RENDER_MODE_PARTIAL);
  lv_display_set_color_format(g_disp, LV_COLOR_FORMAT_RGB565); lv_display_set_flush_cb(g_disp, flush_cb);
  lv_indev_t* in = lv_indev_create(); lv_indev_set_type(in, LV_INDEV_TYPE_POINTER); lv_indev_set_read_cb(in, indev_read);
  static Mock mock; ux_set_backend(&mock); ux_theme_init(0); haptics.begin();
  static FakeRadio radio; static ToneMic mic;
  OsBootCfg cfg{}; cfg.linkTransport = &radio; cfg.mic = &mic; cfg.fwVersion = "gate";
  cfg.hooks.faceVisible = [] { return true; }; cfg.hooks.wakeScreen = [] {}; cfg.hooks.keepAwake = [] {}; cfg.hooks.writeUtc = [](int64_t) {};
  os_boot(cfg); step(300);
  drag(205, 470, 205, 280, 300); up(); step(600);
  pad("482915"); pad("482915"); step(600);
  EXPECT(osSecurity.unlocked(), "device unlocked");

  // Setup app: no vault control, even through the "Theme and clock" row
  launch("settings"); click("Theme and clock");
  EXPECT(find_text("Screen dim"), "Setup opens display settings");
  EXPECT(!find_text("Change PIN") && !find_text("Factory reset") && !find_text("Auto-lock ") , "no vault rows from Setup");
  os_home(); step(500);

  // Vault app before its PIN: the control centre is system-wide but carries nothing of the vault
  launch("vault");
  drag(205, 8, 205, 330, 260); up(); step(700);
  EXPECT(!find_text("Dashboard") && !find_text("AP mode") && !find_text("Vault settings"), "no vault items in the control centre");
  ux_panel_reset(); step(500);
  vault_pin("1234");
  EXPECT(ux_list_alive(), "vault unlocked");
  shot("gate_list");
  tap(16 + 22, 60 + 21); step(700);                        // the gear chip at the start of the chip row
  EXPECT(find_text("Menu"), "the gear button opens the vault menu");
  shot("gate_menu");
  ux_nav_pop(); step(700);

  auto open_menu = [] { ux_nav_push(ux_vault_menu_page()); step(700); };
  open_menu();
  EXPECT(find_text("Dashboard") && find_text("AP mode") && find_text("Vault settings") && find_text("Lock vault"), "menu rows");
  click("Dashboard");
  EXPECT(mock.m == UxMode::DASHBOARD, "Dashboard starts from the vault menu");
  ux_modeinfo_show(UxMode::DASHBOARD); step(700);
  EXPECT(ux_modeinfo_open(UxMode::DASHBOARD), "its page is shown inside the vault");
  os_home(); step(700);
  EXPECT(mock.m == UxMode::BLE, "leaving the app ends Dashboard");
  const int depth = ux_nav_depth();
  ux_modeinfo_show(UxMode::DASHBOARD); step(700);          // a switch that completed late
  EXPECT(ux_nav_depth() == depth && !ux_modeinfo_open(UxMode::DASHBOARD), "no Dashboard page outside the vault");

  // dialogs on the top layer must not survive leaving the app
  launch("vault"); vault_pin("1234"); open_menu(); click("Vault settings");
  EXPECT(find_text("Change PIN") && find_text("Factory reset") && !find_text("Screen dim"), "vault settings page");
  shot("gate_vsettings");
  click("Change PIN");
  EXPECT(find_text("Enter current PIN"), "PIN keypad open");
  os_lock_device(false); step(900);
  EXPECT(!find_text("Enter current PIN"), "PIN keypad closed by device lock");

  drag(205, 470, 205, 280, 300); up(); step(600); pad("482915"); step(600);
  os_home(); step(400);
  launch("vault"); vault_pin("1234"); open_menu(); click("Vault settings"); click("Factory reset");
  EXPECT(find_text("Erase the vault and all secrets?"), "erase confirmation open");
  os_home(); step(700);
  EXPECT(!find_text("Erase the vault and all secrets?"), "erase confirmation closed on leaving");

  // leaving during the 70 ms before key derivation must not touch the freed lock page
  launch("vault");
  for (const char* c = "1234"; *c; c++) { int s = ux_lock_slot_of(*c - '0'); int col = s <= 8 ? s % 3 : 1, row = s <= 8 ? s / 3 : 3; tap(27 + col * 116 + 52, 240 + row * 68 + 28); }
  down(27 + 2 * 116 + 52, 240 + 3 * 68 + 28); step(20); g_touch.down = false; step(20);
  os_home(); step(900);
  EXPECT(!ux_list_alive(), "no vault list appears after leaving");

  // Lock vault from the menu
  launch("vault"); vault_pin("1234"); open_menu(); click("Lock vault"); step(700);
  EXPECT(!ux_list_alive() && mock.lockCalls > 0, "Lock vault returns to the vault PIN");

  printf("ui gate: %d passed, %d failed\n", g_ok, g_bad);
  return g_bad ? 1 : 0;
}
