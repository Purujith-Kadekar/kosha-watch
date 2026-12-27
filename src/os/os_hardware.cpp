#include "os/os_hardware.h"
#include "os/os_port.h"
#include "ux_backend.h"
#include "haptic_manager.h"
#if OS_DEVICE
#include <esp_heap_caps.h>
#endif

static_assert((int)OsHaptic::Off == (int)UxHaptic::Off, "OsHaptic mirrors UxHaptic");
static_assert((int)OsBeep::Lock == (int)UxBeep::Lock, "OsBeep mirrors UxBeep");

namespace { void (*s_wake)() = nullptr; void (*s_keep)() = nullptr; }

void os_hardware_set_hooks(void (*wake)(), void (*keep)()) { s_wake = wake; s_keep = keep; }
void os_haptic(OsHaptic h) { haptics.play((UxHaptic)h); }
void os_audio_beep(OsBeep b) { ux_backend().beep((UxBeep)b); }
void os_alert_start() { haptics.startAlert(); }
void os_alert_stop() { haptics.stopAlert(); }
void os_alert_once() { haptics.alertOnce(); }
OsBattery os_battery() { UxBattery b = ux_backend().battery(); return {b.percent, b.charging, b.usb}; }
OsClock os_clock() {
  UxClock c = ux_backend().now();
  return {c.valid, c.hour, c.minute, c.second, c.day, c.month, c.year, c.weekday};
}
int  os_display_brightness() { return ux_backend().brightness(); }
void os_display_set_brightness(int v) { ux_backend().setBrightness(v); }
void os_display_wake() { if (s_wake) s_wake(); }
void os_display_keep_awake() { if (s_keep) s_keep(); }
bool os_ble_ready() { return ux_backend().bleReadyToType(); }
bool os_ble_type_text(const char* text, bool enter) { return text && ux_backend().typeText(text, enter); }
size_t os_heap_free_total() {
#if OS_DEVICE
  return heap_caps_get_free_size(MALLOC_CAP_8BIT);
#else
  return os_heap_free();
#endif
}
