#pragma once
// os_hardware.h — the gate between apps/shell and the drivers. Apps include this, never a driver header.
// Call from the UI task (LVGL callbacks, timers, event handlers). Storage is os/os_storage.h (namespaced).
#include <stdint.h>
#include <stddef.h>

enum class OsHaptic : uint8_t { Tick = 0, Click, Back, Ok, Error, Lock, Off };
enum class OsBeep : uint8_t { Tick = 0, Ok, Error, Lock };
struct OsBattery { int percent; bool charging; bool usb; };
struct OsClock { bool valid; int hour, minute, second, day, month, year, weekday; };   // local time, weekday 0 = Sunday

void      os_haptic(OsHaptic h);
void      os_audio_beep(OsBeep b);
void      os_alert_start();                        // alarm / timer / reminder vibration (60 s max, ignores the Vibration switch)
void      os_alert_stop();
void      os_alert_once();                         // one alert burst (missed reminder)
OsBattery os_battery();
OsClock   os_clock();
int       os_display_brightness();                 // 8..255
void      os_display_set_brightness(int v);
void      os_display_wake();                       // system wants to be seen (alarm)
void      os_display_keep_awake();                 // the user is busy on screen
bool      os_ble_ready();                          // a host is connected for typing
bool      os_ble_type_text(const char* text, bool pressEnter);
size_t    os_heap_free_total();                    // internal + PSRAM (0 on host)

void      os_hardware_set_hooks(void (*wake)(), void (*keepAwake)());   // kernel only
