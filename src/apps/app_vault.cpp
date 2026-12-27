// Vault app: the existing, tested vault UI hosted inside WatchOS. The vault keeps its own PIN/key (never derived from the device PIN)
// and is locked whenever the app is left — Home, device lock and swipe-back all end in destroy().
#include "os/shell.h"
#include "os/os_apphost.h"
#include "ux_screens.h"
#include "ux_backend.h"
#include "ux_widgets.h"
#include "ux_nav.h"

namespace {
bool g_active = false;
class VaultApp : public WatchApp {
public:
  const OsAppInfo& info() const override { static const OsAppInfo i = {"vault", "Vault", UX_I_SHIELD, 0, true}; return i; }
  lv_obj_t* create(AppCtx&) override { g_active = true; return ux_lock_page(); }
  void destroy() override {                                                     // leaving the app always closes the vault session
    g_active = false; ux_backend().lockVault();
    ux_vault_overlays_close();             // Change PIN keypad / erase confirmation must not outlive the app
    ux_backend().setMode(UxMode::BLE);      // and ends AP/Dashboard: they run with Bluetooth released, and only the vault can show them
  }
};
VaultApp inst;
}
WatchApp* os_app_vault() { return &inst; }

// The dashboard (AP mode, vault settings, lock ...) belongs to the Vault app only, after its PIN.
bool os_panel_allowed() { return g_active && ux_list_alive(); }

// Vault auto-lock / vault reset: lock the vault page inside the app if it is on screen, otherwise just close the session.
void os_vault_lock_if_active() {
  if (g_active) ux_vault_lock(); else ux_backend().lockVault();
}
