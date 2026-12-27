#pragma once
// Kernel-owned stopwatch and countdown: they keep running when the Clock app is closed (apps are foreground-only).
#include "os/stopwatch.h"
Stopwatch& os_stopwatch();
CountdownTimer& os_countdown();
void os_timers_service();        // UI task (os_ui_tick): fires the "timer done" notification
