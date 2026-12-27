// Public-API only, so the same file builds against v6.7 and this firmware.
//   compat write <sd-dir> <pin>   |   compat dump <sd-dir> <pin>   |   compat edit <sd-dir> <pin>
#include "Arduino.h"
#include "SD.h"
#include "vault_manager.h"
#include "sd_manager.h"
static void set(char* d, size_t n, const char* s) { snprintf(d, n, "%s", s); }
int main(int argc, char** argv) {
  if (argc < 4) return 2;
  g_sdRoot = argv[2];
  extern SdManager sd; sd.begin();
  static VaultManager v; v.begin();
  const char* cmd = argv[1]; const char* pin = argv[3];
  if (!strcmp(cmd, "write")) {
    v.factoryReset();
    if (!v.setPin(FIRST_BOOT_PIN_SENTINEL, pin)) return 3;
    for (int i = 0; i < 40; i++) {
      static VaultEntryRW e; memset(&e, 0, sizeof e);
      e.type = i % 4; e.favorite = i % 5 == 0;
      char b[64]; snprintf(b, sizeof b, "site-%02d", i); set(e.site, sizeof e.site, b);
      set(e.user, sizeof e.user, "user@example.com"); set(e.pass, sizeof e.pass, "p@ss-w0rd");
      set(e.notes, sizeof e.notes, "a note"); set(e.url, sizeof e.url, "https://example.com");
      if (!v.addEntry(e, pin)) { fprintf(stderr, "add %d: %s\n", i, v.lastSaveError()); return 4; }
    }
  }
  v.loadFromSD(pin);
  if (v.count() == 0) { fprintf(stderr, "load failed: %s\n", v.lastLoadErrorStr()); return 5; }
  if (!strcmp(cmd, "edit")) {
    for (int i = 0; i < 20; i++) {
      static VaultEntryRW e; memset(&e, 0, sizeof e);
      set(e.site, sizeof e.site, v.entryAt(3).site); set(e.user, sizeof e.user, "user@example.com");
      char b[32]; snprintf(b, sizeof b, "changed-%d", i); set(e.pass, sizeof e.pass, b);
      if (!v.updateEntry(3, e, pin)) return 6;
    }
    if (!v.deleteEntry(5, pin)) return 7;
  }
  for (int i = 0; i < v.count(); i++) {
    VaultEntry e = v.entryAt(i);
    printf("%d|%s|%s|%s|%d|%d|%s|%s\n", i, e.site, e.user, e.pass, e.type, e.favorite, e.notes, e.url);
  }
  return 0;
}
