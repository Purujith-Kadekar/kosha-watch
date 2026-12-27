#include "ux_screens.h"
#include "ux_widgets.h"
#include "ux_nav.h"
#include "haptic_manager.h"
#include <vector>
#include <string>
#include <string.h>
#include <stdio.h>

// ═══════════════════════════════════════════════════════════════════════════════
//  Entry detail — no buttons to "show" or "go back":
//    * tap a hidden value to reveal it (hides again after 8 s)
//    * long values scroll (marquee) when revealed
//    * swipe from the left edge to go back
// ═══════════════════════════════════════════════════════════════════════════════
static const int SIDE = 16;                       // portrait side margins
static const int CARD_W = UX_W - 2 * SIDE;
static const int CARD_H = 76;
static const int TYPE_BTN_W = 72;
static const int REVEAL_MS = 8000;
static const char* MASK = "\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2";

struct Field { const char* label; std::string value; bool secret; bool typeable; };

// ── a value card ─────────────────────────────────────────────────────────────
struct FieldUI {
  lv_obj_t* marq;
  lv_obj_t* eye;
  std::string value;
  bool secret;
  bool shown;
  lv_timer_t* hideTimer;
};

static void field_hide(FieldUI* f) {
  f->shown = false;
  ux_marquee_set(f->marq, MASK);
  ux_marquee_set_color(f->marq, ux_pal.text2);
  if (f->eye) lv_label_set_text(f->eye, UX_I_EYE);
  if (f->hideTimer) { lv_timer_delete(f->hideTimer); f->hideTimer = nullptr; }
}
static void hide_timer_cb(lv_timer_t* t) {
  FieldUI* f = (FieldUI*)lv_timer_get_user_data(t);
  f->hideTimer = nullptr;
  lv_timer_delete(t);
  field_hide(f);
}
static void field_toggle(FieldUI* f) {
  if (!f->secret) return;
  if (f->shown) { field_hide(f); return; }
  f->shown = true;
  ux_marquee_set(f->marq, f->value.c_str());
  ux_marquee_set_color(f->marq, ux_pal.text);
  if (f->eye) lv_label_set_text(f->eye, UX_I_EYE_OFF);
  if (f->hideTimer) lv_timer_delete(f->hideTimer);
  f->hideTimer = lv_timer_create(hide_timer_cb, REVEAL_MS, f);
  lv_timer_set_repeat_count(f->hideTimer, 1);
}
static void field_card_action(void* ctx) { field_toggle((FieldUI*)ctx); }
static void field_delete_cb(lv_event_t* e) {
  FieldUI* f = (FieldUI*)lv_event_get_user_data(e);
  if (f->hideTimer) lv_timer_delete(f->hideTimer);
  delete f;
}

static void type_value_action(void* ctx) {
  const std::string* v = (const std::string*)ctx;
  UxBackend& be = ux_backend();
  if (!be.bleReadyToType()) { be.beep(UxBeep::Error); haptics.play(UxHaptic::Error); ux_toast("Connect Bluetooth first", UX_TOAST_ERROR); return; }
  if (be.typeText(v->c_str(), false)) { be.beep(UxBeep::Ok); haptics.play(UxHaptic::Click); ux_toast("Typed", UX_TOAST_OK); }
  else { be.beep(UxBeep::Error); haptics.play(UxHaptic::Error); ux_toast("Could not type", UX_TOAST_ERROR); }
}

static lv_obj_t* add_type_button(lv_obj_t* card, const std::string* payload) {
  lv_obj_t* b = ux_plain(card, CARD_W - TYPE_BTN_W, 0, TYPE_BTN_W, CARD_H);
  lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_t* sep = ux_plain(b, 0, 16, 1, CARD_H - 32);
  lv_obj_set_style_bg_color(sep, ux_pal.line, 0);
  lv_obj_set_style_bg_opa(sep, LV_OPA_COVER, 0);
  lv_obj_t* ic = ux_icon(b, UX_I_KEYBOARD, UX_ICON_M, ux_pal.accent);
  lv_obj_center(ic);
  ux_tappable(b, type_value_action, (void*)payload);
  return b;
}

// persistent copies of the strings given to callbacks (freed with the page)
struct DetailUI {
  lv_obj_t* page;
  lv_obj_t* scroll;
  int idx;
  std::vector<std::string*> keep;
  lv_timer_t* totpTimer;
  lv_obj_t* totpCode;
  lv_obj_t* totpArc;
  std::string totpPlain;
  UxEntry cache;          // only used while building
};

static void add_field(DetailUI* d, const Field& fd) {
  FieldUI* f = new FieldUI();
  f->value = fd.value; f->secret = fd.secret; f->shown = false; f->hideTimer = nullptr; f->eye = nullptr;

  lv_obj_t* card = ux_card(d->scroll, CARD_W, CARD_H);
  lv_obj_add_event_cb(card, field_delete_cb, LV_EVENT_DELETE, f);

  int rightPad = fd.typeable ? TYPE_BTN_W + 8 : 20;
  lv_obj_t* lab = ux_label(card, fd.label, UX_F_CAPTION, ux_pal.text3);
  lv_obj_set_pos(lab, 20, 8);

  f->marq = ux_marquee(card, CARD_W - 20 - rightPad, UX_F_BODY, fd.secret ? ux_pal.text2 : ux_pal.text, false, ux_pal.surface);
  lv_obj_set_pos(f->marq, 20, 34);
  ux_marquee_set(f->marq, fd.secret ? MASK : fd.value.c_str());

  if (fd.secret) {
    f->eye = ux_icon(card, UX_I_EYE, UX_ICON_S, ux_pal.text3);
    lv_obj_set_pos(f->eye, CARD_W - rightPad - 26, 10);
    ux_tappable(card, field_card_action, f);
  }
  if (fd.typeable) {
    std::string* keep = new std::string(fd.value);
    d->keep.push_back(keep);
    add_type_button(card, keep);
  }
}

// ── notes: two lines, tap to expand ──────────────────────────────────────────
struct NotesUI { lv_obj_t* card; lv_obj_t* label; lv_obj_t* chev; bool open; int collapsedH; int fullH; int clipH; };
static void notes_h_cb(void* var, int32_t v) { lv_obj_set_height((lv_obj_t*)var, v); }
static void notes_action(void* ctx) {
  NotesUI* n = (NotesUI*)ctx;
  if (n->fullH <= n->collapsedH) return;
  haptics.play(UxHaptic::Tick);
  n->open = !n->open;
  if (n->open) {                                  // release the 2-line clip so every line shows
    lv_label_set_long_mode(n->label, LV_LABEL_LONG_WRAP);
    lv_obj_set_height(n->label, LV_SIZE_CONTENT);
  }
  lv_anim_t a; lv_anim_init(&a);
  lv_anim_set_var(&a, n->card);
  lv_anim_set_exec_cb(&a, notes_h_cb);
  lv_anim_set_values(&a, lv_obj_get_height(n->card), n->open ? n->fullH : n->collapsedH);
  lv_anim_set_duration(&a, 220);
  lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
  if (!n->open) {                                 // re-apply the clip once the card has shrunk
    lv_anim_set_user_data(&a, n);
    lv_anim_set_completed_cb(&a, [](lv_anim_t* an) {
      NotesUI* nn = (NotesUI*)lv_anim_get_user_data(an);
      lv_label_set_long_mode(nn->label, LV_LABEL_LONG_DOT);
      lv_obj_set_height(nn->label, nn->clipH);
    });
  }
  lv_anim_start(&a);
  lv_obj_set_style_transform_rotation(n->chev, n->open ? 2700 : 900, 0);   // chevron: down = collapsed, up = open
}
static void notes_delete_cb(lv_event_t* e) { delete (NotesUI*)lv_event_get_user_data(e); }

static void add_notes(DetailUI* d, const std::string& text) {
  const lv_font_t* f = UX_F_BODY;
  int lineH = lv_font_get_line_height(f);
  int innerW = CARD_W - 40;
  lv_point_t sz;
  lv_text_get_size(&sz, text.c_str(), f, 0, 0, innerW, LV_TEXT_FLAG_NONE);
  int collapsedLines = 2;
  int collapsedH = 38 + collapsedLines * lineH + 14;
  int fullH = 38 + sz.y + 14;
  if (fullH < collapsedH) collapsedH = fullH;

  NotesUI* n = new NotesUI(); n->open = false; n->collapsedH = collapsedH; n->fullH = fullH; n->clipH = collapsedLines * lineH; n->chev = nullptr;
  lv_obj_t* card = ux_card(d->scroll, CARD_W, collapsedH);
  n->card = card;
  lv_obj_set_style_transform_pivot_y(card, collapsedH / 2, 0);
  lv_obj_t* lab = ux_label(card, "Notes", UX_F_CAPTION, ux_pal.text3);
  lv_obj_set_pos(lab, 20, 8);
  n->label = ux_label(card, text.c_str(), f, ux_pal.text);
  lv_obj_set_width(n->label, innerW);
  lv_label_set_long_mode(n->label, LV_LABEL_LONG_DOT);
  lv_obj_set_height(n->label, collapsedLines * lineH);
  lv_obj_set_pos(n->label, 20, 34);
  if (fullH > collapsedH) {
    lv_obj_t* ch = ux_icon(card, UX_I_CHEV_R, UX_ICON_S, ux_pal.text3);
    lv_obj_set_pos(ch, CARD_W - 40, 10);
    lv_obj_set_style_transform_pivot_x(ch, 6, 0);
    lv_obj_set_style_transform_pivot_y(ch, 10, 0);
    lv_obj_set_style_transform_rotation(ch, 900, 0);
    n->chev = ch;
  }
  ux_tappable(card, notes_action, n);
  lv_obj_add_event_cb(card, notes_delete_cb, LV_EVENT_DELETE, n);
}

// ── TOTP ─────────────────────────────────────────────────────────────────────
static void totp_update(DetailUI* d) {
  UxEntry e;
  if (!ux_backend().entryAt(d->idx, e)) return;
  char code[8]; int left = 0;
  if (!ux_backend().totpCode(e, code, left)) return;
  d->totpPlain = code;
  char grouped[12]; snprintf(grouped, sizeof(grouped), "%.3s %s", code, code + 3);
  // Redraw only on change: this runs 4x a second and each setter invalidates.
  if (strcmp(lv_label_get_text(d->totpCode), grouped) != 0) lv_label_set_text(d->totpCode, grouped);
  else if (lv_arc_get_value(d->totpArc) == left) return;
  lv_arc_set_value(d->totpArc, left);
  lv_obj_set_style_arc_color(d->totpArc, left <= 5 ? ux_pal.danger : ux_pal.accent, LV_PART_INDICATOR);
}
static void totp_timer_cb(lv_timer_t* t) { totp_update((DetailUI*)lv_timer_get_user_data(t)); }
static void totp_type_action(void* ctx) {
  DetailUI* d = (DetailUI*)ctx;
  UxBackend& be = ux_backend();
  if (!be.bleReadyToType()) { be.beep(UxBeep::Error); haptics.play(UxHaptic::Error); ux_toast("Connect Bluetooth first", UX_TOAST_ERROR); return; }
  if (be.typeText(d->totpPlain.c_str(), false)) { be.beep(UxBeep::Ok); haptics.play(UxHaptic::Click); ux_toast("Code typed", UX_TOAST_OK); }
  else { be.beep(UxBeep::Error); haptics.play(UxHaptic::Error); ux_toast("Could not type", UX_TOAST_ERROR); }
}

static void add_totp(DetailUI* d) {
  lv_obj_t* card = ux_card(d->scroll, CARD_W, CARD_H + 8);
  lv_obj_t* lab = ux_label(card, "One-time code", UX_F_CAPTION, ux_pal.text3);
  lv_obj_set_pos(lab, 20, 8);
  d->totpCode = ux_label(card, "--- ---", UX_F_KEYPAD, ux_pal.text);
  lv_obj_set_pos(d->totpCode, 20, 30);
  d->totpArc = lv_arc_create(card);
  lv_obj_set_size(d->totpArc, 40, 40);
  lv_arc_set_rotation(d->totpArc, 270);
  lv_arc_set_bg_angles(d->totpArc, 0, 360);
  lv_arc_set_range(d->totpArc, 0, 30);
  lv_obj_remove_style(d->totpArc, nullptr, LV_PART_KNOB);
  lv_obj_remove_flag(d->totpArc, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_style_arc_width(d->totpArc, 5, LV_PART_MAIN);
  lv_obj_set_style_arc_width(d->totpArc, 5, LV_PART_INDICATOR);
  lv_obj_set_style_arc_color(d->totpArc, ux_pal.surface2, LV_PART_MAIN);
  lv_obj_set_style_arc_color(d->totpArc, ux_pal.accent, LV_PART_INDICATOR);
  lv_obj_set_pos(d->totpArc, CARD_W - TYPE_BTN_W - 56, (CARD_H + 8 - 40) / 2);

  lv_obj_t* b = ux_plain(card, CARD_W - TYPE_BTN_W, 0, TYPE_BTN_W, CARD_H + 8);
  lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_t* sep = ux_plain(b, 0, 16, 1, CARD_H - 24);
  lv_obj_set_style_bg_color(sep, ux_pal.line, 0);
  lv_obj_set_style_bg_opa(sep, LV_OPA_COVER, 0);
  lv_obj_t* ic = ux_icon(b, UX_I_KEYBOARD, UX_ICON_M, ux_pal.accent);
  lv_obj_center(ic);
  ux_tappable(b, totp_type_action, d);
  totp_update(d);
  d->totpTimer = lv_timer_create(totp_timer_cb, 250, d);
}

// ── primary action ───────────────────────────────────────────────────────────
static void type_login_action(void* ctx) {
  DetailUI* d = (DetailUI*)ctx;
  UxBackend& be = ux_backend();
  UxEntry en;
  if (!be.entryAt(d->idx, en)) return;
  if (!be.bleReadyToType()) { be.beep(UxBeep::Error); haptics.play(UxHaptic::Error); ux_toast("Connect Bluetooth first", UX_TOAST_ERROR); return; }
  if (be.typeLogin(en)) { be.beep(UxBeep::Ok); haptics.play(UxHaptic::Click); ux_toast("Login typed", UX_TOAST_OK); }
  else { be.beep(UxBeep::Error); haptics.play(UxHaptic::Error); ux_toast("Could not type", UX_TOAST_ERROR); }
}

static void add_primary(DetailUI* d, const char* text) {
  lv_obj_t* p = lv_obj_create(d->scroll);
  lv_obj_remove_style_all(p);
  lv_obj_add_style(p, &ux_st_pill, 0);
  lv_obj_add_style(p, &ux_st_pill_pr, LV_STATE_PRESSED);
  lv_obj_set_size(p, CARD_W, 58);
  lv_obj_remove_flag(p, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_flag(p, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_style_transform_pivot_x(p, CARD_W / 2, 0);
  lv_obj_set_style_transform_pivot_y(p, 29, 0);
  lv_obj_set_flex_flow(p, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(p, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(p, 12, 0);
  lv_obj_t* ic = ux_icon(p, UX_I_KEYBOARD, UX_ICON_M, ux_pal.on_accent);
  (void)ic;
  lv_obj_t* l = lv_label_create(p);
  lv_label_set_text(l, text);
  lv_obj_set_style_text_font(l, UX_F_BODY_B, 0);
  ux_tappable(p, type_login_action, d);
}

static void page_delete_cb(lv_event_t* e) {
  DetailUI* d = (DetailUI*)lv_event_get_user_data(e);
  if (d->totpTimer) lv_timer_delete(d->totpTimer);
  for (auto* s : d->keep) delete s;
  delete d;
}

static void push_if(std::vector<Field>& v, const char* label, const char* val, bool secret, bool typeable) {
  if (val && val[0]) v.push_back({label, std::string(val), secret, typeable});
}

static const char* TYPE_NAMES[4] = {"LOGIN", "CARD", "IDENTITY", "NOTE"};

lv_obj_t* ux_detail_page(int idx) {
  DetailUI* d = new DetailUI();
  d->idx = idx; d->totpTimer = nullptr; d->totpCode = nullptr; d->totpArc = nullptr;
  UxEntry e;
  if (!ux_backend().entryAt(idx, e)) { memset(&e, 0, sizeof(e)); }
  d->page = ux_nav_new_page();
  lv_obj_t* page = d->page;

  // scrolling content
  d->scroll = ux_plain(page, 0, UX_TITLE_H, UX_W, UX_H - UX_TITLE_H);
  ux_make_scroll_y(d->scroll);
  lv_obj_add_flag(d->scroll, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_flex_flow(d->scroll, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_flex_align(d->scroll, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_top(d->scroll, 2, 0);
  lv_obj_set_style_pad_bottom(d->scroll, 76, 0);
  lv_obj_set_style_pad_row(d->scroll, 9, 0);

  // type / folder caption
  char cap[64];
  snprintf(cap, sizeof(cap), "%s%s%s%s", TYPE_NAMES[e.type & 3], e.folder && e.folder[0] ? "  \xC2\xB7  " : "",
           e.folder ? e.folder : "", e.favorite ? "  \xC2\xB7  Favorite" : "");
  lv_obj_t* capl = ux_label(d->scroll, cap, UX_F_CAPTION, ux_pal.text3);
  lv_obj_set_width(capl, CARD_W);
  lv_obj_set_style_pad_left(capl, 6, 0);

  std::vector<Field> fields;
  switch (e.type) {
    case 0:  // login
      if (e.user[0] || e.pass[0]) add_primary(d, "Type login");
      push_if(fields, "Username", e.user, false, true);
      push_if(fields, "Password", e.pass, true, true);
      push_if(fields, "Website", e.url, false, false);
      break;
    case 1:  // card
      push_if(fields, "Cardholder", e.cardholder, false, false);
      push_if(fields, "Card number", e.cardNumber, true, true);
      push_if(fields, "Expires", e.exp, false, true);
      push_if(fields, "Security code", e.cvv, true, true);
      break;
    case 2: {  // identity
      std::string name = std::string(e.firstName) + (e.firstName[0] && e.lastName[0] ? " " : "") + e.lastName;
      push_if(fields, "Name", name.c_str(), false, false);
      push_if(fields, "Email", e.email, false, true);
      push_if(fields, "Phone", e.phone, false, true);
      push_if(fields, "Address", e.address, false, false);
      std::string cityLine = std::string(e.city) + (e.city[0] && (e.state[0] || e.postal[0]) ? ", " : "") + e.state +
                             ((e.state[0] && e.postal[0]) ? " " : "") + e.postal;
      push_if(fields, "City", cityLine.c_str(), false, false);
      push_if(fields, "Country", e.country, false, false);
      push_if(fields, "SSN", e.ssn, true, true);
      push_if(fields, "Passport", e.passport, true, true);
      push_if(fields, "License", e.license, true, true);
      break;
    }
    default: break;
  }
  for (auto& f : fields) add_field(d, f);
  if (e.type == 0 && e.totp[0]) add_totp(d);
  if (e.notes && e.notes[0]) add_notes(d, e.notes);

  ux_fade(page, 0, UX_TITLE_H, UX_W, 14, UX_FADE_TOP, ux_pal.bg);
  ux_fade(page, 0, UX_H - 44, UX_W, 44, UX_FADE_BOTTOM, ux_pal.bg);
  ux_titlebar(page, e.site && e.site[0] ? e.site : "Entry");

  lv_obj_add_event_cb(page, page_delete_cb, LV_EVENT_DELETE, d);
  return page;
}
