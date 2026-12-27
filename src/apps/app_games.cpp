// 2048 — swipe on the board. Unfinished games and the best score persist.
#include "os/shell.h"
#include "os/game2048.h"
#include "os/os_storage.h"
#include "os/os_port.h"
#include "ux_widgets.h"
#include "os/os_hardware.h"
#include "ux_nav.h"
#include <stdio.h>
#include <string.h>

namespace {
// GX must stay above ux_nav's 56 px side band, or a right swipe that starts on the first column also means "Back".
const int T = 68, GAP = 8, GX = (UX_W - (4 * T + 3 * GAP)) / 2, GY = UX_TITLE_H + 96;
static_assert(GX > 56, "2048 grid overlaps the edge-swipe band");
struct GUI { Game2048 g; lv_obj_t *page, *board, *cell[4][4], *lbl[4][4], *score, *best, *over;
             uint8_t shown[16]; uint32_t shownScore, shownBest, savedBest; bool dirty; };
GUI* ui = nullptr;

lv_color_t tile_color(int e) {
  static const uint32_t C[12] = {0x23262B, 0x3A4252, 0x43557A, 0x3F6FB8, 0x2F9E8F, 0x45B26B, 0xC9B03C, 0xE58A3A, 0xE5573D, 0xD4398C, 0x9B4FE0, 0x6E5CFF};
  return lv_color_hex(C[e < 0 ? 0 : e > 11 ? 11 : e]);
}
void save() {
  uint8_t b[24]; for (int r = 0; r < 4; r++) for (int c = 0; c < 4; c++) b[r * 4 + c] = ui->g.cell(r, c);
  uint32_t s = ui->g.score(); memcpy(b + 16, &s, 4); os_kv_set("g2048", "state", b, 20);
  if (ui->g.best() != ui->savedBest) { ui->savedBest = ui->g.best(); os_kv_set_u32("g2048", "best", ui->savedBest); }
  ui->dirty = false;
}
void flush_cb(lv_timer_t*) { if (ui && ui->dirty) save(); }      // one flash write per burst of swipes, not one per swipe
void draw() {                                                    // touches only what changed, so only that is redrawn
  char b[24];
  for (int r = 0; r < 4; r++) for (int c = 0; c < 4; c++) {
    int e = ui->g.cell(r, c);
    if (ui->shown[r * 4 + c] == e) continue;
    ui->shown[r * 4 + c] = (uint8_t)e;
    lv_obj_set_style_bg_color(ui->cell[r][c], tile_color(e), 0);
    if (e) { snprintf(b, sizeof b, "%lu", (unsigned long)ui->g.value(r, c)); lv_label_set_text(ui->lbl[r][c], b);
             lv_obj_set_style_text_font(ui->lbl[r][c], e < 7 ? UX_F_HEAD : e < 10 ? UX_F_BODY_B : UX_F_CAPTION, 0); lv_obj_center(ui->lbl[r][c]); }
    else lv_label_set_text(ui->lbl[r][c], "");
  }
  if (ui->g.score() != ui->shownScore) { ui->shownScore = ui->g.score(); snprintf(b, sizeof b, "%lu", (unsigned long)ui->shownScore); lv_label_set_text(ui->score, b); }
  if (ui->g.best() != ui->shownBest) { ui->shownBest = ui->g.best(); snprintf(b, sizeof b, "%lu", (unsigned long)ui->shownBest); lv_label_set_text(ui->best, b); }
  bool over = ui->g.over(), hidden = lv_obj_has_flag(ui->over, LV_OBJ_FLAG_HIDDEN);
  if (over && hidden) lv_obj_remove_flag(ui->over, LV_OBJ_FLAG_HIDDEN); else if (!over && !hidden) lv_obj_add_flag(ui->over, LV_OBJ_FLAG_HIDDEN);
}
void move(G2Dir d) { if (ui->g.move(d)) { os_haptic(OsHaptic::Tick); ui->dirty = true; draw(); } else os_haptic(OsHaptic::Error); }
void gesture_cb(lv_event_t* e) {
  if (!ui) return;
  lv_dir_t d = lv_indev_get_gesture_dir(lv_indev_active());
  if (d == LV_DIR_LEFT) move(G2Dir::Left); else if (d == LV_DIR_RIGHT) move(G2Dir::Right); else if (d == LV_DIR_TOP) move(G2Dir::Up); else if (d == LV_DIR_BOTTOM) move(G2Dir::Down);
  (void)e;
}
void new_game(void*) { if (!ui) return; ui->g.reset(os_millis() * 2654435761u + 7); ui->dirty = true; draw(); }
class GamesApp : public WatchApp {
public:
  const OsAppInfo& info() const override { static const OsAppInfo i = {"2048", "2048", UX_I_STAR, 2, true}; return i; }
  lv_obj_t* create(AppCtx& ctx) override {
    ui = new GUI(); ui->page = os_app_page("2048");
    ui->g.reset(os_millis() | 1);
    uint8_t b[24]; bool any = false;
    if (os_kv_get("g2048", "state", b, sizeof b) == 20) for (int i = 0; i < 16; i++) any = any || (b[i] >= 1 && b[i] <= 16);
    if (any) { ui->g.clear(); for (int i = 0; i < 16; i++) ui->g.setCell(i / 4, i % 4, b[i] > 16 ? 0 : b[i]); uint32_t s; memcpy(&s, b + 16, 4); ui->g.setScore(s); }
    ui->savedBest = os_kv_get_u32("g2048", "best", 0);
    ui->g.setBest(ui->savedBest > ui->g.score() ? ui->savedBest : ui->g.score());
    memset(ui->shown, 0xFF, sizeof ui->shown); ui->shownScore = ui->shownBest = 0xFFFFFFFFu; ui->dirty = !any;
    lv_obj_t* sc = ux_card(ui->page, 150, 64); lv_obj_set_pos(sc, 30, UX_TITLE_H + 10); lv_obj_remove_flag(sc, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_pad_hor(sc, 14, 0); lv_obj_set_style_pad_ver(sc, 6, 0);
    ux_label(sc, "SCORE", UX_F_CAPTION, ux_pal.text3); ui->score = ux_label(sc, "0", UX_F_BODY_B, ux_pal.text); lv_obj_align(ui->score, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    lv_obj_t* bs = ux_card(ui->page, 120, 64); lv_obj_set_pos(bs, 190, UX_TITLE_H + 10); lv_obj_remove_flag(bs, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_pad_hor(bs, 14, 0); lv_obj_set_style_pad_ver(bs, 6, 0);
    ux_label(bs, "BEST", UX_F_CAPTION, ux_pal.text3); ui->best = ux_label(bs, "0", UX_F_BODY_B, ux_pal.text); lv_obj_align(ui->best, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    lv_obj_t* nb = ux_card(ui->page, 60, 64); lv_obj_set_pos(nb, 320, UX_TITLE_H + 10); lv_obj_center(ux_icon(nb, UX_I_REFRESH, UX_ICON_M, ux_pal.text2)); ux_tappable(nb, new_game, nullptr);
    ui->board = lv_obj_create(ui->page); lv_obj_remove_style_all(ui->board); lv_obj_set_size(ui->board, UX_W, 4 * T + 3 * GAP + 20); lv_obj_set_pos(ui->board, 0, GY - 10);
    lv_obj_add_flag(ui->board, (lv_obj_flag_t)(LV_OBJ_FLAG_CLICKABLE | UX_NAV_OWNS_SWIPE)); lv_obj_remove_flag(ui->board, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(ui->board, LV_OBJ_FLAG_GESTURE_BUBBLE);      // otherwise LV_EVENT_GESTURE goes to the screen, not to the board
    lv_obj_add_event_cb(ui->board, gesture_cb, LV_EVENT_GESTURE, nullptr);
    for (int r = 0; r < 4; r++) for (int c = 0; c < 4; c++) {
      lv_obj_t* t = lv_obj_create(ui->board); lv_obj_remove_style_all(t); lv_obj_set_size(t, T, T); lv_obj_set_pos(t, GX + c * (T + GAP), 10 + r * (T + GAP));
      lv_obj_set_style_radius(t, 14, 0); lv_obj_set_style_bg_opa(t, LV_OPA_COVER, 0); lv_obj_remove_flag(t, (lv_obj_flag_t)(LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE));
      ui->cell[r][c] = t; ui->lbl[r][c] = ux_label(t, "", UX_F_HEAD, ux_pal.text); lv_obj_center(ui->lbl[r][c]);
    }
    ui->over = ux_card(ui->page, UX_W - 80, 150); lv_obj_center(ui->over); lv_obj_set_style_bg_color(ui->over, ux_pal.surface2, 0); lv_obj_set_style_border_width(ui->over, 2, 0); lv_obj_set_style_border_color(ui->over, ux_pal.accent, 0);
    lv_obj_t* ol = ux_label(ui->over, "Game over", UX_F_HEAD, ux_pal.text); lv_obj_align(ol, LV_ALIGN_TOP_MID, 0, 10);
    lv_obj_t* ob = os_pill_button(ui->over, "New game", 200, new_game, nullptr); lv_obj_align(ob, LV_ALIGN_BOTTOM_MID, 0, -4);
    lv_obj_add_flag(ui->over, LV_OBJ_FLAG_HIDDEN);
    draw();
    ctx.timer(flush_cb, 2000, nullptr);
    return ui->page;
  }
  void suspend() override { if (ui && ui->dirty) save(); }
  void destroy() override { if (ui && ui->dirty) save(); delete ui; ui = nullptr; }
};
GamesApp inst;
}
WatchApp* os_app_games() { return &inst; }
