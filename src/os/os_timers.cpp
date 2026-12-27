#include "os/os_timers.h"
#include "os/os_port.h"
#include "os/shell.h"
static Stopwatch sw; static CountdownTimer cd;
Stopwatch& os_stopwatch() { return sw; }
CountdownTimer& os_countdown() { return cd; }
void os_timers_service() {
  if (cd.takeFired(os_millis())) os_notify(OsNotifyKind::Alarm, "Timer done", "Your countdown has finished");
}
