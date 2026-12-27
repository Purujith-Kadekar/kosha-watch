// ── virtual time + input ─────────────────────────────────────────────────────
extern uint32_t g_os_ms;
static uint32_t tick_cb() { return g_os_ms; }
struct { int x = 0, y = 0; bool down = false; } g_touch;
static void indev_read(lv_indev_t* in, lv_indev_data_t* d) {
  { static int lx = -1, ly = -1; static bool ld = false;
    if (g_touch.x != lx || g_touch.y != ly || g_touch.down != ld) {
      lx = g_touch.x; ly = g_touch.y; ld = g_touch.down;
      ux_nav_touch_feed(in, lx, ly, ld, lv_tick_get());       // same hook the device driver calls
    } }
  d->point.x = g_touch.x; d->point.y = g_touch.y;
  d->state = g_touch.down ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}

// ── display → framebuffer ────────────────────────────────────────────────────
static uint16_t fb[UX_W * UX_H];
static lv_display_t* g_disp;
static void flush_cb(lv_display_t* d, const lv_area_t* a, uint8_t* px) {
  int w = a->x2 - a->x1 + 1;
  uint16_t* src = (uint16_t*)px;
  for (int y = a->y1; y <= a->y2; y++) {
    // LV_COLOR_16_SWAP: pixels arrive big-endian (the panel wire order);
    // un-swap into the native-endian host framebuffer.
    for (int x = 0; x < w; x++) {
      uint16_t p = src[(y - a->y1) * w + x];
      fb[y * UX_W + a->x1 + x] = (uint16_t)((p >> 8) | (p << 8));
    }
  }
  lv_display_flush_ready(d);
}
static void step(int ms) { for (int t = 0; t < ms; t += 4) { g_os_ms += 4; os_service(); os_ui_tick(); lv_timer_handler(); } }

static void shot(const char* name) {
  step(40);
  lv_refr_now(g_disp);
  char path[128]; snprintf(path, sizeof(path), "shots/%s.ppm", name);
  FILE* f = fopen(path, "wb");
  fprintf(f, "P6\n%d %d\n255\n", UX_W, UX_H);
  for (int i = 0; i < UX_W * UX_H; i++) {
    uint16_t p = fb[i];
    uint8_t r = ((p >> 11) & 31) * 255 / 31, g = ((p >> 5) & 63) * 255 / 63, b = (p & 31) * 255 / 31;
    fputc(r, f); fputc(g, f); fputc(b, f);
  }
  fclose(f);
}

// ── touch helpers ────────────────────────────────────────────────────────────
static void down(int x, int y) { g_touch.x = x; g_touch.y = y; g_touch.down = true; step(30); }
static void move(int x, int y, int ms = 30) { g_touch.x = x; g_touch.y = y; step(ms); }
static void up() { g_touch.down = false; step(30); }
static void tap(int x, int y) { down(x, y); step(50); up(); step(60); }
static void drag(int x0, int y0, int x1, int y1, int ms) {
  down(x0, y0);
  int n = ms / 16;
  for (int i = 1; i <= n; i++) move(x0 + (x1 - x0) * i / n, y0 + (y1 - y0) * i / n, 16);
}


// Tap the object whose first child label's text contains `needle` (chips,
// cards, keys). Returns true if found+tapd. Searches the active screen and
// layer_top, recursively — robust against scroll position.
static bool tap_label(const char* needle, int sub = 0) {
  step(2500);                                          // let any momentum glide from a previous drag finish (a touch on a gliding list only catches it)
  int found = 0;
  // lv_label_get_text on a non-label reads garbage -> check the class first.
  std::function<lv_obj_t*(lv_obj_t*)> search = [&](lv_obj_t* root) -> lv_obj_t* {
    uint32_t n = lv_obj_get_child_count(root);
    for (uint32_t i = 0; i < n; i++) {
      lv_obj_t* c = lv_obj_get_child(root, i);
      if (lv_obj_has_flag(c, LV_OBJ_FLAG_HIDDEN)) continue;          // nobody can tap what is not shown
      if (lv_obj_check_type(c, &lv_label_class)) {
        const char* t = lv_label_get_text(c);
        if (t && strstr(t, needle)) {
          // return the tappable PARENT (the chip/card), not the label itself
          lv_obj_t* target = lv_obj_get_parent(c);
          if (found == sub) return target;
          found++;
        }
      }
      lv_obj_t* r = search(c);
      if (r) return r;
    }
    return nullptr;
  };
  lv_obj_t* target = search(lv_screen_active());
  if (!target) target = search(lv_layer_top());
  if (!target) return false;
  // v5.8: bring the target into view first, so layout changes (taller pages)
  // can never make a test tap a row that is scrolled off-screen.
  lv_obj_scroll_to_view_recursive(target, LV_ANIM_OFF);
  lv_refr_now(NULL);
  lv_area_t a; lv_obj_get_coords(target, &a);
  tap((a.x1 + a.x2) / 2, (a.y1 + a.y2) / 2);
  return true;
}

