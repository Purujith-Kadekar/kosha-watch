#include "ux_screens.h"
#include <stdlib.h>
#ifdef ESP_PLATFORM
#include <esp_heap_caps.h>
#endif
#include "ux_widgets.h"
#include "ux_nav.h"
#include "ux_theme.h"
#include "haptic_manager.h"
#include "ap_mode_manager.h"
#include "serial_protocol.h"
#include <stdio.h>
#include <cstring>       // memset (was transitively via Arduino.h; be self-contained)

// WiFi.softAPgetStationNum() without dragging the whole Arduino WiFi header
// into every TU that includes this file: the harness stubs this out.
#ifdef ARDUINO
  #include <WiFi.h>
  static int WiFi_softAP_station_count() { return (int)WiFi.softAPgetStationNum(); }
#else
  static int WiFi_softAP_station_count() { return 0; }   // host harness: no radio
#endif

// ═════════════════════════════════════════════════════════════════════════════
//  Mode info pages — pushed when a connection mode is started from the control
//  panel. They show the credentials the user needs on the other side.
//
//  v5.7: the ORIGINAL firmware's mechanism is restored 1:1 (the user asked for
//  a copy, not a redesign):
//    AP page:  SSID / password / code rows + live "Waiting/CONNECTED" status
//              (ticked like updateApInfoScreen), BACK = stop AP -> vault list,
//              NEW SSID = regenerateCredentials() + full refresh, QR button =
//              full-screen WiFi QR (the old firmware drew it inline; the round
//              portrait glass gets a dedicated page so it can be BIG).
//    Dashboard: big pairing code + live "Waiting for connection/CONNECTED"
//              (updateDashboardCodeScreen behaviour), BACK = exit dashboard,
//              NEW CODE = serialProto->regenerateCode() + refresh.
//  Both pages watch the mode from a 500 ms timer and leave (BACK to the vault)
//  when the manager stops itself (AP idle timeout), exactly like the old
//  updateApInfoScreen()'s "if (!isActive()) transitionTo(Screen::VAULT)".
// ═════════════════════════════════════════════════════════════════════════════

// ── QR overlay (pushed page, full screen) ────────────────────────────────────
// WiFi-join QR: "WIFI:S:<ssid>;T:WPA;P:<pass>;H:false;;" — the phone's camera
// joins the AP from the QR alone. Same string + QR version/ECC as the old
// qr_display.cpp (ricmoo/QRCode encoder), rendered into an LVGL canvas here.
#include <qrcode.h>
#define QR_VERSION 4            // 33x33 modules, ECC-M: fits ~50 byte WiFi strings

// Draw 1 px per module into a SMALL canvas (33+2*4 = 41 px, ~3.4 KB), then let
// the image widget upscale it (nearest-neighbour, antialias off) to the display
// size. Full-size RGB565 at 287 px would need a ~165 KB buffer — not available.
// Canvas is an lv_image subclass, so set_scale works on it directly.
static lv_obj_t* qr_canvas_from(lv_obj_t* parent, const char* text, int size) {
  uint8_t qrData[qrcode_getBufferSize(QR_VERSION)];      // 137 B on stack (v4), like the old qr_display.cpp
  QRCode q;
  if (qrcode_initText(&q, qrData, QR_VERSION, ECC_MEDIUM, text) != 0) return nullptr;
  const int quiet = 4;                                    // spec: 4-module quiet zone
  const int total = q.size + 2 * quiet;                   // 41 px for v4
  static void* cbuf = nullptr;                            // RGB565, allocated once, outside internal .bss
  if (!cbuf) {
#ifdef ESP_PLATFORM
    cbuf = heap_caps_malloc((33 + 8) * (33 + 8) * 2 + LV_DRAW_BUF_ALIGN, MALLOC_CAP_SPIRAM);
#else
    cbuf = malloc((33 + 8) * (33 + 8) * 2 + LV_DRAW_BUF_ALIGN);
#endif
  }
  if (!cbuf) return nullptr;
  lv_obj_t* cv = lv_canvas_create(parent);
  lv_canvas_set_buffer(cv, lv_draw_buf_align(cbuf, LV_COLOR_FORMAT_RGB565), total, total, LV_COLOR_FORMAT_RGB565);
  lv_canvas_fill_bg(cv, lv_color_white(), LV_OPA_COVER);
  for (int r = 0; r < q.size; r++)
    for (int c = 0; c < q.size; c++)
      if (qrcode_getModule(&q, c, r))
        lv_canvas_set_px(cv, quiet + c, quiet + r, lv_color_black(), LV_OPA_COVER);
  // upscale to `size` px: 256 = 100%, so scale = size/total * 256
  int scale256 = size * 256 / total;
  lv_image_set_scale(cv, (uint32_t)scale256);
  lv_image_set_antialias(cv, false);                      // crisp module edges
  lv_obj_set_size(cv, size, size);                        // layout box matches the drawn size
  return cv;
}

struct QrUI { lv_obj_t* page; };
static QrUI* g_qr = nullptr;

static void qr_delete_cb(lv_event_t* e) {
  QrUI* u = (QrUI*)lv_event_get_user_data(e);
  if (g_qr == u) g_qr = nullptr;
  delete u;
}

lv_obj_t* ux_qr_page(const char* ssid, const char* password) {
  QrUI* u = new QrUI();
  g_qr = u;
  u->page = ux_nav_new_page();

  char text[96];
  snprintf(text, sizeof(text), "WIFI:S:%s;T:WPA;P:%s;H:false;;", ssid, password);

  // white plate so the QR scans on the dark theme too
  lv_obj_t* plate = ux_plain(u->page, 0, 0, UX_W, UX_H);
  lv_obj_set_style_bg_color(plate, lv_color_white(), 0);
  lv_obj_set_style_bg_opa(plate, LV_OPA_COVER, 0);

  lv_obj_t* cv = qr_canvas_from(u->page, text, 298);
  if (cv) {
    lv_obj_align(cv, LV_ALIGN_TOP_MID, 0, 84);
    lv_obj_t* cap = ux_label(u->page, "Scan to join Wi-Fi", UX_F_BODY_B, lv_color_black());
    lv_obj_align(cap, LV_ALIGN_TOP_MID, 0, 418);
    lv_obj_t* hint = ux_label(u->page, "Camera \xC2\xB7 Wi-Fi \xC2\xB7 connect", UX_F_CAPTION, lv_color_hex(0x606060));
    lv_obj_align(hint, LV_ALIGN_TOP_MID, 0, 448);
  } else {
    lv_obj_t* e = ux_label(u->page, "QR too long", UX_F_BODY, lv_color_black());
    lv_obj_align(e, LV_ALIGN_CENTER, 0, 0);
  }

  ux_titlebar(u->page, "Wi-Fi QR");
  lv_obj_add_event_cb(u->page, qr_delete_cb, LV_EVENT_DELETE, u);
  return u->page;
}

// ── shared bits ──────────────────────────────────────────────────────────────
// v5.8 layout: 20 px side margins (ROW_W 370), 10 px gaps between items, cards
// are flex columns (caption above value) with real padding, buttons are 56 px
// tall (comfortable touch targets) and share the row width equally.
static const int ROW_W = UX_W - 40;
static const int BTN_H = 56;

static void add_row_card(lv_obj_t* parent, const char* label, const char* value,
                         lv_obj_t** valOut = nullptr) {
  lv_obj_t* card = ux_card(parent, ROW_W, 68);
  lv_obj_set_height(card, LV_SIZE_CONTENT);
  lv_obj_set_style_min_height(card, 68, 0);
  lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_flex_align(card, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
  lv_obj_set_style_pad_hor(card, 18, 0);
  lv_obj_set_style_pad_ver(card, 10, 0);
  lv_obj_set_style_pad_row(card, 2, 0);
  lv_obj_t* l = ux_label(card, label, UX_F_CAPTION, ux_pal.text3);
  lv_obj_set_width(l, LV_PCT(100));
  lv_obj_t* v = ux_label(card, value ? value : "", UX_F_BODY_B, ux_pal.text);
  lv_obj_set_width(v, LV_PCT(100));
  lv_label_set_long_mode(v, LV_LABEL_LONG_DOT);
  if (valOut) *valOut = v;
}

// button: fills its share of a flex row (pass w = 0 for "grow"), 56 px tall
static lv_obj_t* btn(lv_obj_t* parent, const char* label, int /*x*/, int /*y*/, int w, int h,
                     UxTapFn fn, void* ctx, bool accent = false) {
  lv_obj_t* b = ux_card(parent, w > 0 ? w : 10, h);
  if (w <= 0) lv_obj_set_flex_grow(b, 1);
  lv_obj_set_flex_flow(b, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(b, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_all(b, 0, 0);
  if (accent) lv_obj_set_style_bg_color(b, ux_pal.accent, 0);
  lv_obj_t* l = ux_label(b, label, UX_F_SMALL, accent ? ux_pal.on_accent : ux_pal.text);
  (void)l;
  ux_tappable(b, fn, ctx);
  return b;
}

static lv_obj_t* btn_row(lv_obj_t* parent) {
  lv_obj_t* row = ux_plain(parent, 0, 0, ROW_W, BTN_H);
  lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(row, 10, 0);
  return row;
}

// icon + title block shared by both pages (flex column items; lv_obj_align is ignored in flex)
static void page_header(lv_obj_t* scroll, const char* glyph, const char* title) {
  ux_icon(scroll, glyph, UX_ICON_L, ux_pal.accent);
  lv_obj_t* t = ux_label(scroll, title, UX_F_BODY_B, ux_pal.text);
  lv_obj_set_width(t, ROW_W);
  lv_obj_set_style_text_align(t, LV_TEXT_ALIGN_CENTER, 0);
}

static lv_obj_t* make_scroll(lv_obj_t* page) {
  lv_obj_t* scroll = ux_plain(page, 0, UX_TITLE_H, UX_W, UX_H - UX_TITLE_H);
  ux_make_scroll_y(scroll);
  lv_obj_add_flag(scroll, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_flex_flow(scroll, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_flex_align(scroll, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_top(scroll, 8, 0);
  lv_obj_set_style_pad_bottom(scroll, 90, 0);
  lv_obj_set_style_pad_row(scroll, 10, 0);
  return scroll;
}

// ═════════════════════════════════════════════════════════════════════════════
//  AP MODE page
// ═════════════════════════════════════════════════════════════════════════════
struct ApUI {
  lv_obj_t* page;
  lv_obj_t* ssidVal;
  lv_obj_t* passVal;
  lv_obj_t* codeVal;
  lv_obj_t* statusDot;      // pulsing green dot
  lv_obj_t* statusLbl;     // "Waiting for a device..." / "CONNECTED"
  lv_timer_t* tick;
  bool wasConnected;
};
static ApUI* g_ap = nullptr;

static void ap_refresh(ApUI* u) {
  APModeManager& ap = APModeManager::getInstance();
  lv_label_set_text(u->ssidVal, ap.ssid());
  lv_label_set_text(u->passVal, ap.wpa2Password());
  lv_label_set_text(u->codeVal, ap.code());
}

static void ap_tick(lv_timer_t* t) {
  ApUI* u = (ApUI*)lv_timer_get_user_data(t);
  if (!u) return;
  APModeManager& ap = APModeManager::getInstance();
  // The manager stopped itself (idle timeout): leave to the vault list, like
  // the old updateApInfoScreen's !isActive() branch. The session is kept.
  if (!ap.isActive()) {
    lv_timer_delete(t); u->tick = nullptr;
    ux_backend().setMode(UxMode::BLE);          // records the request; tick() tears down
    return;
  }
  int clients = WiFi_softAP_station_count();
  bool connected = clients > 0;
  if (connected != u->wasConnected) {
    u->wasConnected = connected;
    lv_label_set_text(u->statusLbl, connected ? "CONNECTED" : "Waiting for a device...");
    lv_obj_set_style_text_color(u->statusLbl, connected ? ux_pal.ok : ux_pal.warn, 0);
    if (connected) { ux_backend().beep(UxBeep::Ok); haptics.play(UxHaptic::Ok); }
  }
  // pulse the dot at 500 ms, exactly like the old screen
  bool on = (lv_tick_get() / 500) % 2 == 0;
  lv_obj_set_style_bg_opa(u->statusDot, on ? LV_OPA_COVER : LV_OPA_20, 0);
}

static void ap_page_delete_cb(lv_event_t* e) {
  ApUI* u = (ApUI*)lv_event_get_user_data(e);
  if (u->tick) lv_timer_delete(u->tick);
  if (g_ap == u) g_ap = nullptr;
  delete u;
}

// BACK: stop AP mode, return to the vault (the old handler kept the session)
static void ap_back(void*) {
  haptics.play(UxHaptic::Back);
  ux_backend().setMode(UxMode::BLE);            // deferred teardown via the runtime tick
  ux_nav_pop();
}

// NEW SSID: rotate ALL credentials + restart the AP (old NEW SSID button)
static void ap_regen(void*) {
  haptics.play(UxHaptic::Tick);
  if (APModeManager::getInstance().regenerateCredentials()) {
    if (g_ap) { g_ap->wasConnected = false; ap_refresh(g_ap); }
    ux_toast("New Wi-Fi credentials", UX_TOAST_OK);
  } else {
    ux_toast("Could not rotate credentials", UX_TOAST_ERROR);
  }
}

// QR: push the full-screen WiFi QR page
static void ap_qr(void*) {
  haptics.play(UxHaptic::Tick);
  APModeManager& ap = APModeManager::getInstance();
  const char* ssid = ap.ssid(), * pass = ap.wpa2Password();
  UxPageFactory make = [ = ]() { return ux_qr_page(ssid, pass); };
  ux_nav_push(ux_qr_page(ssid, pass), make);
}

lv_obj_t* ux_apinfo_page() {
  ApUI* u = new ApUI();
  memset(u, 0, sizeof(*u));
  u->wasConnected = false;
  g_ap = u;
  u->page = ux_nav_new_page();
  APModeManager& ap = APModeManager::getInstance();

  lv_obj_t* scroll = make_scroll(u->page);
  page_header(scroll, UX_I_GLOBE, "AP mode active");

  add_row_card(scroll, "Wi-Fi network (SSID)", ap.ssid(), &u->ssidVal);
  add_row_card(scroll, "Wi-Fi password", ap.wpa2Password(), &u->passVal);
  add_row_card(scroll, "Dashboard code", ap.code(), &u->codeVal);
  add_row_card(scroll, "Open in the browser", "192.168.4.1");

  // live status row (pulse dot + text), centred
  {
    lv_obj_t* row = ux_plain(scroll, 0, 0, ROW_W, 40);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(row, 10, 0);
    u->statusDot = ux_plain(row, 0, 0, 12, 12);
    lv_obj_set_style_radius(u->statusDot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(u->statusDot, ux_pal.ok, 0);
    lv_obj_set_style_bg_opa(u->statusDot, LV_OPA_COVER, 0);
    u->statusLbl = ux_label(row, "Waiting for a device...", UX_F_SMALL, ux_pal.warn);
  }

  // primary action first (full width), then BACK | NEW SSID side by side
  {
    lv_obj_t* r1 = btn_row(scroll);
    btn(r1, "Show Wi-Fi QR", 0, 0, 0, BTN_H, ap_qr, nullptr, true);
    lv_obj_t* r2 = btn_row(scroll);
    btn(r2, "BACK", 0, 0, 0, BTN_H, ap_back, nullptr);
    btn(r2, "NEW SSID", 0, 0, 0, BTN_H, ap_regen, nullptr);
  }

  u->tick = lv_timer_create(ap_tick, 500, u);
  ux_titlebar(u->page, "AP mode");
  lv_obj_add_event_cb(u->page, ap_page_delete_cb, LV_EVENT_DELETE, u);
  return u->page;
}

// ═════════════════════════════════════════════════════════════════════════════
//  DASHBOARD page
// ═════════════════════════════════════════════════════════════════════════════
struct DashUI {
  lv_obj_t* page;
  lv_obj_t* codeVal;
  lv_obj_t* statusLbl;
  lv_timer_t* tick;
  bool wasConnected;
};
static DashUI* g_dash = nullptr;

static void dash_tick(lv_timer_t* t) {
  DashUI* u = (DashUI*)lv_timer_get_user_data(t);
  if (!u) return;
  extern SerialProtocol* uxRuntimeSerial();
  SerialProtocol* sp = uxRuntimeSerial();
  bool connected = sp && sp->sessionEstablished();
  if (connected != u->wasConnected) {
    u->wasConnected = connected;
    lv_label_set_text(u->statusLbl, connected ? "CONNECTED" : "Waiting for connection...");
    lv_obj_set_style_text_color(u->statusLbl, connected ? ux_pal.ok : ux_pal.warn, 0);
    if (connected) { ux_backend().beep(UxBeep::Ok); haptics.play(UxHaptic::Ok); }
    else {
      // v10.4 behaviour: after a disconnect the code auto-rotated — resync it
      if (sp) lv_label_set_text(u->codeVal, sp->code());
    }
  }
}

static void dash_page_delete_cb(lv_event_t* e) {
  DashUI* u = (DashUI*)lv_event_get_user_data(e);
  if (u->tick) lv_timer_delete(u->tick);
  if (g_dash == u) g_dash = nullptr;
  delete u;
}

static void dash_back(void*) {
  haptics.play(UxHaptic::Back);
  ux_backend().setMode(UxMode::BLE);            // deferred teardown via the runtime tick
  ux_nav_pop();
}

static void dash_newcode(void*) {
  extern SerialProtocol* uxRuntimeSerial();
  SerialProtocol* sp = uxRuntimeSerial();
  haptics.play(UxHaptic::Tick);
  if (sp) {
    sp->regenerateCode();
    if (g_dash) lv_label_set_text(g_dash->codeVal, sp->code());
    ux_toast("New pairing code", UX_TOAST_OK);
  }
}

lv_obj_t* ux_dashinfo_page() {
  DashUI* u = new DashUI();
  memset(u, 0, sizeof(*u));
  u->wasConnected = false;
  g_dash = u;
  u->page = ux_nav_new_page();

  extern SerialProtocol* uxRuntimeSerial();
  SerialProtocol* sp = uxRuntimeSerial();

  lv_obj_t* scroll = make_scroll(u->page);
  page_header(scroll, UX_I_KEYBOARD, "Dashboard mode (USB)");
  lv_obj_t* instr = ux_label(scroll, "Enter this code in the desktop app", UX_F_CAPTION, ux_pal.text3);
  lv_obj_set_width(instr, ROW_W);
  lv_obj_set_style_text_align(instr, LV_TEXT_ALIGN_CENTER, 0);

  // the code, BIG and centred
  {
    lv_obj_t* card = ux_card(scroll, ROW_W, 104);
    u->codeVal = ux_label(card, sp ? sp->code() : "------", UX_F_BIG, ux_pal.text);
    lv_obj_center(u->codeVal);
    lv_obj_set_style_text_letter_space(u->codeVal, 6, 0);
  }

  {
    lv_obj_t* row = ux_plain(scroll, 0, 0, ROW_W, 36);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    u->statusLbl = ux_label(row, "Waiting for connection...", UX_F_SMALL, ux_pal.warn);
  }

  // BACK | NEW CODE, equal widths, 56 px tall, nothing clipped
  {
    lv_obj_t* r = btn_row(scroll);
    btn(r, "BACK", 0, 0, 0, BTN_H, dash_back, nullptr);
    btn(r, "NEW CODE", 0, 0, 0, BTN_H, dash_newcode, nullptr, true);
  }

  u->tick = lv_timer_create(dash_tick, 500, u);
  ux_titlebar(u->page, "Dashboard");
  lv_obj_add_event_cb(u->page, dash_page_delete_cb, LV_EVENT_DELETE, u);
  return u->page;
}

// Called by the runtime's processModeSwitch after a successful INIT_NEW — the
// LVGL equivalent of the original transitionTo(Screen::AP_INFO) and
// transitionTo(Screen::DASHBOARD_CODE). BLE mode pushes nothing (the vault
// list is already on top); a toast confirms the switch.
void ux_modeinfo_show(UxMode m) {
#if defined(OS_ENABLED) && OS_ENABLED
  // A mode switch finishes later, on the loop task: by then the user may have left or locked the vault.
  if (m != UxMode::BLE && !ux_list_alive()) return;
#endif
  if (m == UxMode::AP) {
    UxPageFactory make = []() { return ux_apinfo_page(); };
    ux_nav_push(ux_apinfo_page(), make);
    haptics.play(UxHaptic::Ok);
  } else if (m == UxMode::DASHBOARD) {
    UxPageFactory make = []() { return ux_dashinfo_page(); };
    ux_nav_push(ux_dashinfo_page(), make);
    haptics.play(UxHaptic::Ok);
  } else {
    ux_toast("Bluetooth mode", UX_TOAST_OK);
    haptics.play(UxHaptic::Ok);
  }
}


// v6.4: true while the info page for `m` exists (alive in the nav stack). The mode tile uses it:
// if the mode is already running but its page is gone (swipe-back, lock, ...) tapping the tile
// must bring the page back instead of silently doing nothing.
bool ux_modeinfo_open(UxMode m) {
  if (m == UxMode::AP) return g_ap != nullptr;
  if (m == UxMode::DASHBOARD) return g_dash != nullptr;
  return true;
}

// Called by the runtime while no switch is in flight: `m` is the running mode (BLE = none, or vault locked).
// Closes a page whose mode has ended (one pop per call) and brings back a missing one.
void ux_modeinfo_sync(UxMode m) {
  if (ux_nav_busy()) return;
  lv_obj_t* top = ux_nav_top();
  const bool apTop = g_ap && (top == g_ap->page || (g_qr && top == g_qr->page));
  const bool dashTop = g_dash && top == g_dash->page;
  if ((apTop && m != UxMode::AP) || (dashTop && m != UxMode::DASHBOARD)) { ux_nav_pop(); return; }
  if (m != UxMode::BLE && !ux_modeinfo_open(m) && ux_list_alive()) ux_modeinfo_show(m);
}

// ── vault menu: the only way into Dashboard / AP mode / vault settings ────────
static void vm_mode(void* ctx) {
  UxMode want = (UxMode)(intptr_t)ctx;
  UxBackend& be = ux_backend();
  if (be.mode() == want) {                         // already running: bring its page back
    if (!ux_modeinfo_open(want)) ux_modeinfo_show(want);
    return;
  }
  if (be.setMode(want)) haptics.play(UxHaptic::Tick);
  else { haptics.play(UxHaptic::Error); ux_toast("Mode switch busy", UX_TOAST_ERROR); }
}
static void vm_settings(void*) { ux_nav_push(ux_settings_page()); }
static void vm_lock(void*) {
  if (ux_backend().mode() != UxMode::BLE) ux_backend().setMode(UxMode::BLE);
  ux_vault_lock();
}

lv_obj_t* ux_vault_menu_page() {
  lv_obj_t* page = ux_nav_new_page();
  lv_obj_t* body = ux_plain(page, 0, UX_TITLE_H, UX_W, UX_H - UX_TITLE_H);
  ux_make_scroll_y(body);
  lv_obj_set_flex_flow(body, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_flex_align(body, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_row(body, 10, 0);
  lv_obj_set_style_pad_bottom(body, 70, 0);
  static const struct { const char* name; const char* icon; UxTapFn fn; intptr_t ctx; } ROWS[] = {
    {"Dashboard",      UX_I_SLIDERS, vm_mode,     (intptr_t)UxMode::DASHBOARD},
    {"AP mode",        UX_I_REFRESH, vm_mode,     (intptr_t)UxMode::AP},
    {"Vault settings", UX_I_GEAR,    vm_settings, 0},
    {"Lock vault",     UX_I_LOCK,    vm_lock,     0},
  };
  for (const auto& r : ROWS) {
    lv_obj_t* c = ux_card(body, UX_W - 40, 72);
    lv_obj_t* i = ux_icon(c, r.icon, UX_ICON_S, ux_pal.accent);
    lv_obj_align(i, LV_ALIGN_LEFT_MID, 20, 0);
    lv_obj_t* l = ux_label(c, r.name, UX_F_BODY_B, ux_pal.text);
    lv_obj_align(l, LV_ALIGN_LEFT_MID, 62, 0);
    ux_tappable(c, r.fn, (void*)r.ctx);
  }
  ux_titlebar(page, "Menu");
  return page;
}
