#include "os/os_apphost.h"
#include "os/os_events.h"
#include "os/os_port.h"
#include "os/os_security.h"
#include "os/os_chrome.h"
#include "os/os_hardware.h"
#include "ux_nav.h"
#include "ux_widgets.h"
#include <string.h>

lv_timer_t* AppCtx::timer(lv_timer_cb_t cb, uint32_t period, void* user) {
  if (_nt >= 8) { os_logf("[apphost] app %d: timer table full", _idx); return nullptr; }
  lv_timer_t* t = lv_timer_create(cb, period, user);
  _t[_nt++] = t; return t;
}
int AppCtx::subscribe(void (*fn)(const OsEvent&, void*), void* user, uint32_t mask) {
  return os_events_subscribe_user(fn, this, user, mask);   // owner = this ctx, so releaseAll() removes them in one go
}
void AppCtx::ownedDeleted(lv_event_t* e) {
  AppCtx* c = (AppCtx*)lv_event_get_user_data(e);
  for (auto& o : c->_own) if (o == lv_event_get_target(e)) o = nullptr;
}
bool AppCtx::own(lv_obj_t* obj) {
  for (auto& o : _own) if (!o) {
    o = obj; os_overlay_mark_system(obj);                  // not dismissed by a synthetic tap: we delete it ourselves
    lv_obj_add_event_cb(obj, ownedDeleted, LV_EVENT_DELETE, this);
    return true;
  }
  os_logf("[apphost] app %d: overlay table full", _idx); return false;
}
// a timer the app already deleted (or a one-shot LVGL removed) must not be deleted twice
static bool timer_alive(lv_timer_t* t) {
  for (lv_timer_t* i = lv_timer_get_next(nullptr); i; i = lv_timer_get_next(i)) if (i == t) return true;
  return false;
}
void AppCtx::releaseAll() {
  for (int i = 0; i < _nt; i++) if (_t[i] && timer_alive(_t[i])) lv_timer_delete(_t[i]);
  _nt = 0; os_events_unsubscribe_owner(this);
  for (auto& o : _own) if (o) lv_obj_delete(o);            // the DELETE callback clears the slot
}

namespace {
const int MAXAPPS = 12;
WatchApp* apps[MAXAPPS]; int napps = 0;
int fg = -1; lv_obj_t* fgPage = nullptr; AppCtx* fgCtx = nullptr;
uint32_t leaks = 0; int floorBefore = 0; bool stopping = false;
size_t heapBefore = 0, heapPending = 0; uint32_t checkAt = 0;
void forward_event(const OsEvent& e, void* app) { ((WatchApp*)app)->onEvent(e); }
}

namespace OsAppHost {
void registerApp(WatchApp* a) { if (napps < MAXAPPS) apps[napps++] = a; }
int count() { return napps; }
WatchApp* app(int i) { return (i >= 0 && i < napps) ? apps[i] : nullptr; }
int find(const char* id) { for (int i = 0; i < napps; i++) if (!strcmp(apps[i]->info().id, id)) return i; return -1; }
int foreground() { return fg; }
uint32_t leakWarnings() { return leaks; }

bool launch(int idx) {
  if (idx < 0 || idx >= napps || fg >= 0) return false;
  if (ux_nav_busy() || ux_nav_depth() < 1) return false;   // ux_nav_push() would delete the page and leave a ghost app
  if (apps[idx]->info().needsUnlock && !osSecurity.unlocked()) return false;
  checkAt = 0;
  heapBefore = os_heap_free_total();
  floorBefore = ux_nav_floor();
  os_overlays_baseline();                                   // what is already on the top layer is not the app's
  fgCtx = new AppCtx(idx);
  lv_obj_t* page = apps[idx]->create(*fgCtx);
  if (!page) { fgCtx->releaseAll(); delete fgCtx; fgCtx = nullptr; return false; }
  fg = idx; fgPage = page;
  fgCtx->subscribe(forward_event, apps[idx], 0xFFFFFFFFu);
  // "back from the app's root page" must land on the shell: tell nav the shell below is the floor.
  ux_nav_push(page);
  ux_nav_set_floor(ux_nav_depth() - 1);           // pages below the app root belong to the shell
  apps[idx]->resume();
  os_events_post(OS_EV_APP_STARTED, idx);
  os_chrome_update();
  return true;
}

void stopForeground() {
  if (fg < 0 || stopping) return;
  stopping = true;
  int idx = fg; WatchApp* a = apps[idx];
  os_overlays_dismiss_app();                               // dialogs first, while the app can still answer them
  a->suspend(); a->destroy();
  if (fgCtx) { fgCtx->releaseAll(); delete fgCtx; fgCtx = nullptr; }
  fg = -1; fgPage = nullptr;
  ux_nav_set_floor(floorBefore);
  os_events_post(OS_EV_APP_STOPPED, idx);
  os_chrome_update();
  // pages may still be queued for async deletion: measure a little later (every exit path, not just back-swipe)
  heapPending = heapBefore; checkAt = os_millis() + 600; if (!checkAt) checkAt = 1;
  stopping = false;}

bool back() {
  if (fg < 0) return false;
  if (apps[fg]->onBack()) return true;
  return ux_nav_pop();
}

// nav popped back to a shell page: the app root is gone -> run the teardown
void onPagePopped(lv_obj_t* revealed) {
  (void)revealed;
  if (fg >= 0 && ux_nav_depth() <= ux_nav_floor()) {      // the app's root page (index == floor) was popped
    stopForeground();
  }
}
void service(uint32_t nowMs) {
  if (!checkAt || fg >= 0 || (int32_t)(nowMs - checkAt) < 0) return;
  checkAt = 0;
  size_t after = os_heap_free_total();
  if (heapPending && after + 2048 < heapPending) { leaks++; os_logf("[apphost] possible leak: %u bytes not returned", (unsigned)(heapPending - after)); }
}
bool foregroundWantsAlwaysOn() { return fg >= 0 && apps[fg]->wantsAlwaysOn(); }
void resetForTest() { checkAt = 0; stopping = false; fg = -1; fgPage = nullptr; fgCtx = nullptr; napps = 0; leaks = 0; }
}
