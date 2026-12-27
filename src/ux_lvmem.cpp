// LVGL's allocator on the device: PSRAM first, so apps never eat the internal RAM the wake word engine needs.
// The draw buffers are separate (ux_port.cpp) and stay internal.
#if __has_include(<lvgl.h>)
#include <lvgl.h>
#if LV_USE_STDLIB_MALLOC == LV_STDLIB_CUSTOM
#include <esp_heap_caps.h>

#define LV_CAPS (MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)

extern "C" {
void lv_mem_init(void) {}
void lv_mem_deinit(void) {}
lv_mem_pool_t lv_mem_add_pool(void*, size_t) { return nullptr; }
void lv_mem_remove_pool(lv_mem_pool_t) {}
void* lv_malloc_core(size_t n) {
  void* p = heap_caps_malloc(n, LV_CAPS);
  return p ? p : heap_caps_malloc(n, MALLOC_CAP_8BIT);
}
void* lv_realloc_core(void* old, size_t n) {
  void* p = heap_caps_realloc(old, n, LV_CAPS);
  return p ? p : heap_caps_realloc(old, n, MALLOC_CAP_8BIT);
}
void lv_free_core(void* p) { heap_caps_free(p); }
void lv_mem_monitor_core(lv_mem_monitor_t*) {}
lv_result_t lv_mem_test_core(void) { return LV_RESULT_OK; }
}
#endif
#endif
