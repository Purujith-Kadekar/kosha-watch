#include "ux_port.h"
#include "ux_splash.h"
#include "ux_theme.h"
#include "ux_backend.h"
#include "ux_widgets.h"
#include "ux_nav.h"
#include "board_config.h"
#include "board_i2c.h"
#include "co5300_qspi.h"
#include "os/os_aod.h"
#include <esp_heap_caps.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>
#include <atomic>
#include <math.h>

static Co5300Qspi s_panel;
static lv_display_t* s_disp = nullptr;
static lv_indev_t* s_indev = nullptr;
static SemaphoreHandle_t s_mtx = nullptr;
static TaskHandle_t s_task = nullptr;
static volatile bool s_paused = false;
static volatile bool s_swallow = false;
static volatile bool s_aod = false;                    // always-on display render mode
static bool s_panelOn = true;                          // false = DISPOFF/SLPIN
static bool s_aodLight = false;                        // LVGL task: draw the AOD frame, then panel on
static bool s_touchOk = false;

// PORTRAIT: LVGL canvas == panel orientation, 410 x 502, flushed straight down.
// 32-line strips: 410*32*2 = 26.2 KB per buffer (two = 52.4 KB) — Espressif's
// perf guide puts the sweet spot at 10-25 % of the screen (~10 % here), in
// INTERNAL SRAM, double-buffered. That is what lets the CPU render strip N+1
// while DMA streams strip N (the async flush below).
static const int BUF_LINES = 32;
static const int BUF_LINES_LOW = 16;          // while the wake word engine needs internal RAM
static uint8_t* s_b1 = nullptr;               // the two draw buffers
static uint8_t* s_b2 = nullptr;
static std::atomic<int> s_lines{0};           // their current height
static std::atomic<bool> s_lowRam{false};

// ── locking ──────────────────────────────────────────────────────────────────
void ux_port_lock()   { if (s_mtx) xSemaphoreTakeRecursive(s_mtx, portMAX_DELAY); }
void ux_port_unlock_quiet() { if (s_mtx) xSemaphoreGiveRecursive(s_mtx); }
void ux_port_unlock() {
  if (!s_mtx) return;
  xSemaphoreGiveRecursive(s_mtx);
  // Another task (BLE, main loop) just touched the UI: wake the LVGL task so
  // the change is drawn now rather than after its idle sleep (up to 100 ms).
  if (s_task && xTaskGetCurrentTaskHandle() != s_task) xTaskNotifyGive(s_task);
}

// ── display ──────────────────────────────────────────────────────────────────
// CO5300 needs even start / even size: widen every invalidated area to even bounds.
static void rounder_cb(lv_event_t* e) {
  lv_area_t* a = (lv_area_t*)lv_event_get_param(e);   // LV_EVENT_INVALIDATE_AREA passes the area as the event parameter
  a->x1 &= ~1; a->y1 &= ~1; a->x2 |= 1; a->y2 |= 1;
  if (a->x2 > UX_W - 1) a->x2 = UX_W - 1;
  if (a->y2 > UX_H - 1) a->y2 = UX_H - 1;
}

// Portrait: the canvas is already in panel orientation. LVGL renders with
// LV_COLOR_16_SWAP (big-endian RGB565) — exactly the byte order the CO5300
// wants on the QSPI wire — so the DMA engine streams straight out of the LVGL
// draw buffer. Zero copies, zero per-pixel work in the flush.
//
// The flush is ASYNC: it queues the DMA transaction and returns immediately
// (no lv_display_flush_ready here). LVGL starts rendering the next strip into
// the other buffer right away; when it needs the buffer back it calls
// flush_wait_cb below, which blocks on the ISR-fed completion queue instead of
// spinning the CPU. This render/wire overlap is what turns 15 fps into 60.
static void flush_cb(lv_display_t* d, const lv_area_t* a, uint8_t* px_map) {
  const int w = a->x2 - a->x1 + 1;
  const int h = a->y2 - a->y1 + 1;
  s_panel.drawAsync((uint16_t)a->x1, (uint16_t)a->y1, (uint16_t)w, (uint16_t)h,
                    (const uint16_t*)px_map);
}

// Called by LVGL when it must have the buffer back: block until DMA finished.
// (LVGL clears its `flushing` flag itself when this returns — see lv_refr.c
// wait_for_flushing(); no flush_ready() call needed on this path.)
static void flush_wait_cb(lv_display_t* d) {
  (void)d;
  s_panel.waitAsync();
}

// ── touch (FT3168) ───────────────────────────────────────────────────────────
// Portrait, native panel coordinates: the FT3168 reports in the panel's own
// orientation, so the axes line up with the LVGL canvas 1:1.
static bool read_raw(int& nx, int& ny, uint8_t& fingers) {
  uint8_t b[5];
  if (!i2cReadRegs(FT3168_I2C_ADDR, 0x02, b, sizeof(b))) return false;
  fingers = b[0] & 0x0F;
  nx = ((b[1] & 0x0F) << 8) | b[2];
  ny = ((b[3] & 0x0F) << 8) | b[4];
#if TOUCH_SWAP_XY
  { int t = nx; nx = ny; ny = t; }
#endif
#if TOUCH_INVERT_X
  nx = (LCD_WIDTH - 1) - nx;
#endif
#if TOUCH_INVERT_Y
  ny = (LCD_HEIGHT - 1) - ny;
#endif
  return true;
}

// v5.8 TOUCH PIPELINE
// Before: LVGL's indev read timer polled the FT3168 from INSIDE lv_timer_handler().
// All LVGL timers share that one call, so while a frame was being rendered
// (20-40 ms for a full-screen move) NO touch was read at all: effective touch
// rate == frame rate, and a quick flick (press -> move -> release in <30 ms)
// was often seen as a single sample, or not at all. The "100 Hz independent of
// render" comment was not true.
//
// Now: a dedicated task (core 0, priority 5) reads the controller
//   * immediately on the INT falling edge (first-contact latency ~1 ms), and
//   * every 4 ms (250 Hz — faster than the controller reports) while a finger
//     is down,
// and pushes every distinct sample into a small lock-free ring. The LVGL read
// callback drains the ring (continue_reading), so EVERY sample reaches LVGL in
// order even if the render took 40 ms. It also wakes the LVGL task, so a touch
// no longer waits for the next 10-20 ms timer tick.
struct TouchSample { int16_t x, y; uint8_t down; uint32_t t; };
static const int RING_N = 32;                         // power of two
static TouchSample s_ring[RING_N];
static std::atomic<uint8_t> s_rHead{0}, s_rTail{0};   // producer / consumer
static TaskHandle_t s_touchTask = nullptr;
static volatile uint32_t s_lastTouchMs = 0;           // last time the finger did anything

static void ring_push(int x, int y, bool down, uint32_t t) {
  uint8_t h = s_rHead.load(std::memory_order_relaxed);
  uint8_t n = (uint8_t)((h + 1) & (RING_N - 1));
  if (n == s_rTail.load(std::memory_order_acquire)) return;   // full: drop newest move (never blocks)
  s_ring[h] = {(int16_t)x, (int16_t)y, (uint8_t)down, t};
  s_rHead.store(n, std::memory_order_release);
}
static bool ring_pop(TouchSample& o) {
  uint8_t t = s_rTail.load(std::memory_order_relaxed);
  if (t == s_rHead.load(std::memory_order_acquire)) return false;
  o = s_ring[t];
  s_rTail.store((uint8_t)((t + 1) & (RING_N - 1)), std::memory_order_release);
  return true;
}

static void touch_read_cb(lv_indev_t* indev, lv_indev_data_t* d) {
  static int lx = 0, ly = 0; static bool ldown = false;
  TouchSample sm;
  if (ring_pop(sm)) {
    lx = sm.x; ly = sm.y; ldown = sm.down;
    if (!s_swallow) ux_nav_touch_feed(indev, lx, ly, ldown, sm.t);   // edge swipes / panel pull: see EVERY sample, with its true timestamp
    if (s_swallow) {                                  // finger that woke the screen: ignore until it lifts
      if (!ldown) s_swallow = false;
      d->point.x = lx; d->point.y = ly; d->state = LV_INDEV_STATE_RELEASED;
      d->continue_reading = (s_rHead.load(std::memory_order_acquire) != s_rTail.load(std::memory_order_relaxed));
      return;
    }
  }
  d->point.x = lx; d->point.y = ly;
  d->state = (ldown && !s_swallow) ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
  d->continue_reading = (s_rHead.load(std::memory_order_acquire) != s_rTail.load(std::memory_order_relaxed));
}

static void IRAM_ATTR touch_isr() {
  if (!s_touchTask) return;
  BaseType_t hp = pdFALSE;
  vTaskNotifyGiveFromISR(s_touchTask, &hp);
  if (hp) portYIELD_FROM_ISR();
}

static void touch_task(void*) {
  int lastX = -1, lastY = -1; bool lastDown = false; bool down = false;
  float fx = 0, fy = 0; uint32_t fT = 0; bool fValid = false;
  for (;;) {
    if (s_paused) {          // dark (incl. AOD): PowerManager polls for wake; wakePanel() notifies
      ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
      if (lastDown) { ring_push(lastX, lastY, false, (uint32_t)millis()); lastDown = false; }
      down = false; fValid = false;
      continue;
    }
    // Wake on the INT edge; while a finger is down poll every 4 ms; otherwise a
    // 100 ms safety poll in case an edge is ever missed.
    ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(down ? 4 : 100));
    int nx, ny; uint8_t f;
    bool ok = s_touchOk && read_raw(nx, ny, f);
    down = ok && f >= 1 && f <= 2;
    if (down) {
      if (nx < 0) nx = 0; if (nx > UX_W - 1) nx = UX_W - 1;
      if (ny < 0) ny = 0; if (ny > UX_H - 1) ny = UX_H - 1;
      // Anti-jitter: a capacitive controller reports integer pixels with +-1-2 px
      // of noise, which shows up as a shaky list while scrolling slowly. Adaptive
      // smoothing: slow movement is filtered hard, fast movement passes almost
      // unfiltered (alpha -> 1), so there is no perceptible lag in a flick.
      // The FIRST sample of a touch is never filtered (edge-swipe start point).
      uint32_t nowMs = (uint32_t)millis();
      if (!fValid) { fx = (float)nx; fy = (float)ny; fValid = true; }
      else {
        float dtm = (float)(nowMs - fT); if (dtm < 1.0f) dtm = 1.0f;
        float ddx = (float)nx - fx, ddy = (float)ny - fy;
        float speed = sqrtf(ddx * ddx + ddy * ddy) / dtm;          // px/ms
        float a = 0.45f + 0.40f * speed; if (a > 1.0f) a = 1.0f;
        fx += a * ddx; fy += a * ddy;
        nx = (int)(fx + 0.5f); ny = (int)(fy + 0.5f);
      }
      fT = nowMs;
    } else { nx = lastX; ny = lastY; fValid = false; }
    // The waking finger lifted before we ever saw it: no release will come, so drop the swallow here.
    if (!down && !lastDown && s_swallow && s_rHead.load() == s_rTail.load()) s_swallow = false;
    if (down != lastDown || (down && (nx != lastX || ny != lastY))) {
      ring_push(nx < 0 ? 0 : nx, ny < 0 ? 0 : ny, down, (uint32_t)millis());
      lastDown = down; lastX = nx; lastY = ny;
      s_lastTouchMs = (uint32_t)millis();
      if (s_task) xTaskNotifyGive(s_task);            // render/process NOW, not at the next timer tick
    } else if (down) {
      s_lastTouchMs = (uint32_t)millis();             // held still: keep the fast indev rate for long-press/drag
    }
  }
}

static bool touch_init() {
  boardI2cBegin();
  pinMode(TP_RESET, OUTPUT);
  digitalWrite(TP_RESET, HIGH); delay(1);
  digitalWrite(TP_RESET, LOW);  delay(20);
  digitalWrite(TP_RESET, HIGH); delay(50);
  pinMode(TP_INT, INPUT_PULLUP);
  if (!i2cProbe(FT3168_I2C_ADDR)) return false;
  // While the screen is ON keep the controller in ACTIVE mode (full scan rate).
  // In monitor mode (the old setting) the first report after a pause arrives
  // late — exactly when you start a fast swipe. It goes back to monitor when
  // the screen sleeps (see PortScreen::sleepPanel). 0xA5 = power mode.
  i2cWriteReg(FT3168_I2C_ADDR, 0xA5, 0x00);
#ifdef UX_TOUCH_PERIOD_ACTIVE
  // OPTIONAL (not enabled by default — register map taken from the FT6x36
  // family, verify against your FT3168 datasheet): 0x88 = active-mode report
  // period, smaller = faster. Try -DUX_TOUCH_PERIOD_ACTIVE=8 and watch the
  // "[UX] touch rate" log line.
  i2cWriteReg(FT3168_I2C_ADDR, 0x88, UX_TOUCH_PERIOD_ACTIVE);
#endif
  delay(20);
  return true;
}

// ── 60 Hz pipeline ───────────────────────────────────────────────────────────
// lv_timer_handler() returns how long it is willing to sleep; in v9 that number
// is already computed against LV_DEF_REFR_PERIOD (16 ms) and the nearest timer.
// The task yields exactly that long, so refreshes land on the 60 Hz grid instead
// of "whenever the loop gets around to it".
//
// The INPUT device gets its own fast timer (LV_INDEV_DEF_READ_PERIOD, 10 ms in
// lv_conf.h) so touch is sampled at up to 100 Hz independent of how heavy a
// frame is — a fast flick used to land between 15 fps frames and never
// registered at all; that is gone.
//
// s_paused now means "full refresh paused" — the AOD 1 fps timer still runs
// (v5.7: the panel stays dark otherwise; the LVGL task was skipping
// lv_timer_handler entirely, freezing the AOD clock).
static volatile int s_fps = 0;
// BATTERY: CPU governor. 240 MHz is only needed while something is moving
// (touch, scroll, page slide). When the UI has been static for 1.5 s the CPU
// drops to 160 MHz (APB stays 80 MHz, so SPI/I2C/USB/BLE are unaffected) and
// returns to 240 MHz the instant a touch arrives. Build with
// -DUX_CPU_GOVERNOR=0 to disable. (Screen-off 80 MHz is PowerManager's job.)
// v6.3: DEFAULT OFF. Switching the CPU frequency at run time while the BLE controller (modem
// sleep on the main XTAL) and WiFi are active is not a supported combination without esp_pm;
// the saving is a few mA, the cost of being wrong is a random freeze. Opt in with
// -DUX_CPU_GOVERNOR=1 only after a long soak test.
#ifndef UX_CPU_GOVERNOR
#define UX_CPU_GOVERNOR 0
#endif
#if CONFIG_PM_ENABLE && UX_CPU_GOVERNOR
#undef UX_CPU_GOVERNOR          // esp_pm owns the clock; setCpuFrequencyMhz() would fight it
#define UX_CPU_GOVERNOR 0
#endif
#ifndef UX_CPU_IDLE_MHZ
#define UX_CPU_IDLE_MHZ 160
#endif
static void cpu_boost()  { if (getCpuFrequencyMhz() < CPU_MHZ_ACTIVE) setCpuFrequencyMhz(CPU_MHZ_ACTIVE); }
static void cpu_relax()  { if (getCpuFrequencyMhz() == CPU_MHZ_ACTIVE) setCpuFrequencyMhz(UX_CPU_IDLE_MHZ); }

static uint8_t* draw_buf(size_t bytes) { return (uint8_t*)heap_caps_malloc(bytes, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT); }

// LVGL task only, between frames: swaps the draw buffers for smaller or full-size ones.
static void apply_draw_buffers() {
  const int want = s_lowRam.load() ? BUF_LINES_LOW : BUF_LINES;
  if (s_lines.load() == want) return;
  ux_port_lock();
  s_panel.waitAsync();                        // the DMA must be done with the old buffers
  const size_t bytes = (size_t)UX_W * want * sizeof(uint16_t);
  uint8_t *a = nullptr, *b = nullptr;
  if (want < s_lines.load()) {                // shrinking: free first, so the small pair always fits
    heap_caps_free(s_b1); heap_caps_free(s_b2);
    a = draw_buf(bytes); b = draw_buf(bytes);
    if (!a) a = (uint8_t*)heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM);
    if (!b) b = (uint8_t*)heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM);
  } else {                                    // growing: keep the small pair unless both big ones fit
    a = draw_buf(bytes); b = draw_buf(bytes);
    if (a && b) { heap_caps_free(s_b1); heap_caps_free(s_b2); }
    else { heap_caps_free(a); heap_caps_free(b); a = b = nullptr; }
  }
  if (a && b) {
    s_b1 = a; s_b2 = b;
    lv_display_set_buffers(s_disp, a, b, bytes, LV_DISPLAY_RENDER_MODE_PARTIAL);
    s_panel.setStripLimit(UX_W * want);
    s_lines.store(want);
  }
  ux_port_unlock();
}

// Any task except while holding the LVGL lock. When asking for RAM, returns once it is free (or after 300 ms).
void ux_port_low_ram(bool on) {
  s_lowRam.store(on);
  if (!s_task) return;
  xTaskNotifyGive(s_task);
  for (int i = 0; on && i < 60 && s_lines.load() != BUF_LINES_LOW; i++) vTaskDelay(pdMS_TO_TICKS(5));
}

static void lvgl_task(void*) {
  uint32_t frames = 0, windowStart = (uint32_t)millis();
  bool aodWas = false;
  uint32_t curIndevPeriod = 16;
  bool woke = true;
  uint32_t lastBusyMs = (uint32_t)millis();
  for (;;) {
    apply_draw_buffers();
    uint32_t wait = 50;
    if (!s_paused || s_aod) {
      // Touch recently active -> read the indev every frame (needed for drag,
      // long-press and the kinetic-scroll glide, which LVGL steps from indev
      // reads). Idle -> 250 ms: the INT-driven touch task wakes us instantly on
      // a new touch anyway, so the idle UI no longer wakes 100x per second.
      uint32_t now0 = (uint32_t)millis();
      uint32_t wantP = (now0 - s_lastTouchMs < 1500) ? 16 : 250;
#if UX_CPU_GOVERNOR
      if (woke) cpu_boost();                          // touch / UI change: full speed BEFORE the frame
#endif
      ux_port_lock();
      if (wantP != curIndevPeriod) { lv_timer_set_period(lv_indev_get_read_timer(s_indev), wantP); curIndevPeriod = wantP; }
      if (s_rHead.load(std::memory_order_acquire) != s_rTail.load(std::memory_order_relaxed))
        lv_timer_ready(lv_indev_get_read_timer(s_indev));       // samples waiting: process on this pass
      wait = lv_timer_handler();
      if (s_aodLight) {                        // here, not in ux_port_aod_set(): rendering needs this task's stack
        s_aodLight = false;
        lv_refr_now(s_disp);                   // fill panel RAM first: no flash of the old screen
        s_panel.displayOn();
        s_panelOn = true;
      }
      ux_port_unlock();
#if UX_CPU_GOVERNOR
      if (wait < 40 || (uint32_t)millis() - s_lastTouchMs < 800) { lastBusyMs = (uint32_t)millis(); cpu_boost(); }
      else if ((uint32_t)millis() - lastBusyMs > 1500) cpu_relax();
#endif
      if (wait < 1) wait = 1;
      if (wait > 100) wait = 100;
      if (s_aod && os_aod_steady()) {
        // AOD: 1 fps is plenty and saves power — sleep ~1 s between minutes.
        if (!aodWas) { aodWas = true; frames = 0; windowStart = (uint32_t)millis(); }
        wait = 1000;
      } else {
        aodWas = false;
        if (++frames >= 60) {                         // FPS window (~1 s at 60 fps)
          uint32_t now = (uint32_t)millis();
          if (now > windowStart) s_fps = (int)(frames * 1000 / (now - windowStart));
          frames = 0; windowStart = now;
        }
      }
    } else {
      // Screen off: no periodic wake at all (it would break light sleep). wakePanel() notifies.
      ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
      continue;
    }
    // Sleep until the next timer is due OR until touch / another task pokes us.
    woke = ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(wait)) != 0;
  }
}

static uint32_t tick_cb() { return (uint32_t)millis(); }

bool ux_port_begin() {
  s_mtx = xSemaphoreCreateRecursiveMutex();
  s_touchOk = touch_init();
  Serial.printf("[UX] touch %s\n", s_touchOk ? "OK (FT3168)" : "NOT FOUND");

  if (!s_panel.begin()) { Serial.println("[UX] panel init FAILED"); return false; }

  // Draw buffers: 2 x (410 x 32) = 52.4 KB in INTERNAL SRAM (Espressif's perf
  // guide: 10-25 % of screen, internal RAM, double-buffered, DMA-fed). If the
  // heap is too fragmented for 32-line strips we DEGRADE instead of falling
  // into PSRAM (a PSRAM draw buffer halves the frame rate — see the perf
  // guide's measured tables), and the panel driver's drawAsync then also
  // drops to its blocking path for oversized strips. 16 lines still holds 60
  // fps for typical partial invalidations.
  int lines = BUF_LINES;
  uint8_t *b1 = nullptr, *b2 = nullptr;
  while (lines >= 16) {
    const size_t bufBytes = (size_t)UX_W * lines * sizeof(uint16_t);
    b1 = (uint8_t*)heap_caps_malloc(bufBytes, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    b2 = (uint8_t*)heap_caps_malloc(bufBytes, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (b1 && b2) break;
    if (b1) { heap_caps_free(b1); b1 = nullptr; }
    if (b2) { heap_caps_free(b2); b2 = nullptr; }
    lines -= 8;
  }
  if (!b1 || !b2) {
    Serial.println("[UX] INTERNAL SRAM too tight for draw buffers");
    // last resort: PSRAM (slower, but the UI still runs)
    const size_t bufBytes = (size_t)UX_W * 16 * sizeof(uint16_t);
    if (!b1) b1 = (uint8_t*)heap_caps_malloc(bufBytes, MALLOC_CAP_SPIRAM);
    if (!b2) b2 = (uint8_t*)heap_caps_malloc(bufBytes, MALLOC_CAP_SPIRAM);
    lines = 16;
  }
  if (!b1 || !b2) { Serial.println("[UX] draw buffer allocation failed"); return false; }
  const size_t bufBytes = (size_t)UX_W * lines * sizeof(uint16_t);

  lv_init();
  lv_tick_set_cb(tick_cb);

  s_b1 = b1; s_b2 = b2; s_lines.store(lines);
  s_disp = lv_display_create(UX_W, UX_H);
  lv_display_set_color_format(s_disp, LV_COLOR_FORMAT_RGB565);
  lv_display_set_buffers(s_disp, b1, b2, bufBytes, LV_DISPLAY_RENDER_MODE_PARTIAL);
  lv_display_set_flush_cb(s_disp, flush_cb);
  lv_display_add_event_cb(s_disp, rounder_cb, LV_EVENT_INVALIDATE_AREA, nullptr);
  // Tell the panel driver how big one strip can be (must cover the flush).
  s_panel.setStripLimit(UX_W * lines);

  s_indev = lv_indev_create();
  lv_indev_set_type(s_indev, LV_INDEV_TYPE_POINTER);
  lv_indev_set_read_cb(s_indev, touch_read_cb);
  // Feel: a flick should glide further, and a drag should grab the list sooner.
  lv_indev_set_scroll_throw(s_indev, 12);           // longer glide after a flick
  lv_indev_set_scroll_limit(s_indev, 4);            // grab after 4 px (was 6): snappier scroll start
  // Sample touch at 100 Hz, independent of the (16 ms) render period: a fast
  // flick between frames is still caught. (v9 API: the read timer's period.)
  lv_timer_set_period(lv_indev_get_read_timer(s_indev), 16);   // adapted at run time by lvgl_task

  // flush_wait_cb is registered AFTER set_flush_cb: LVGL checks its existence
  // (not the registration order) when deciding whether to spin or call us.
  lv_display_set_flush_wait_cb(s_disp, flush_wait_cb);
  ux_splash_show();                                 // boot animation; also replaces LVGL's white screen

  xTaskCreatePinnedToCore(lvgl_task, "lvgl", 12288, nullptr, 3, &s_task, 1);
  if (s_touchOk) {
    xTaskCreatePinnedToCore(touch_task, "touch", 3072, nullptr, 5, &s_touchTask, 0);
    attachInterrupt(digitalPinToInterrupt(TP_INT), touch_isr, FALLING);
  }
  Serial.printf("[UX] LVGL %d.%d.%d up: %dx%d PORTRAIT, %d-line strips, ASYNC DMA flush @60Hz\n",
                LVGL_VERSION_MAJOR, LVGL_VERSION_MINOR, LVGL_VERSION_PATCH,
                UX_W, UX_H, lines);
  return true;
}

int ux_port_fps() { return s_fps; }

// ── Always-On Display ────────────────────────────────────────────────────────
// The dial itself is os_aod (an overlay on lv_layer_top); this layer only switches the panel and the tasks.
static void touch_power(bool active) {
  if (s_touchOk) i2cWriteReg(FT3168_I2C_ADDR, 0xA5, active ? 0x00 : 0x01);   // 1 = monitor mode, still wakes on touch
}

// AOD ON: full UI and touch task stop, panel is lit, LVGL draws only the AOD frame once a second.
// AOD OFF only drops the flag; wakePanel()/sleepPanel() decide what happens next.
void ux_port_aod_set(bool on) {
  if (s_aod == on || !s_disp) return;
  if (on) {
    s_paused = true;
    ux_port_lock();
    s_aod = true;
    if (!s_panelOn) s_aodLight = true;
    touch_power(false);
    ux_port_unlock();                          // also wakes the LVGL task
  } else {
    ux_port_lock();
    s_aod = false;
    s_aodLight = false;
    ux_port_unlock();
  }
}

bool ux_port_aod_active() { return s_aod; }

void ux_port_swallow_touch() { s_swallow = true; }

// ── IScreenCtl ───────────────────────────────────────────────────────────────
struct PortScreen : IScreenCtl {
  void sleepPanel() override {
    s_paused = true;                                // stop rendering first
    ux_port_aod_set(false);
    ux_port_lock(); os_aod_cancel(); ux_port_unlock();               // let an in-flight frame finish
    if (s_panelOn) { s_panel.displayOff(); s_panelOn = false; }
    touch_power(false);
  }
  void wakePanel() override {
    // The finger that woke the screen must not also press something.
    if (s_paused && touchDown()) s_swallow = true;
    ux_port_aod_set(false);
    touch_power(true);                              // full scan rate for the swipe that follows
    if (!s_panelOn) { s_panel.displayOn(); s_panelOn = true; }
    ux_port_lock();
    lv_obj_invalidate(lv_screen_active());
    lv_obj_invalidate(lv_layer_top());
    ux_port_unlock_quiet();
    s_paused = false;
    if (s_task) xTaskNotifyGive(s_task);
    if (s_touchTask) xTaskNotifyGive(s_touchTask);
  }
  void setBrightness(uint8_t b) override { s_panel.setBrightness(b); }
  bool touchDown() override {
    int nx, ny; uint8_t f;
    return s_touchOk && read_raw(nx, ny, f) && f >= 1 && f <= 2;
  }
};
static PortScreen s_screen;
IScreenCtl* ux_port_screen() { return &s_screen; }
