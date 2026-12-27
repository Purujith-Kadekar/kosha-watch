#include "os/os_media.h"
#include <atomic>
static std::atomic<bool> s_mounted{false};
bool os_media_mounted() { return s_mounted.load(); }
void os_media_set_mounted(bool on) { s_mounted.store(on); }
