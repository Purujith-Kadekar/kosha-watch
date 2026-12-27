// Vault behaviour tests against the real VaultManager.  test_vault <empty-dir>
#include "Arduino.h"
#include "SD.h"
#include "Preferences.h"
#include "vault_manager.h"
#include "sd_manager.h"
#include <thread>
#include <sys/stat.h>

static int g_fail = 0, g_pass = 0;
#define CHECK(c) do { if (c) g_pass++; else { g_fail++; printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)

static VaultEntryRW mk(const char* site, const char* pass, int type = 0) {
  VaultEntryRW e; memset(&e, 0, sizeof e);
  e.type = type;
  snprintf(e.site, sizeof e.site, "%s", site);
  snprintf(e.user, sizeof e.user, "u");
  snprintf(e.pass, sizeof e.pass, "%s", pass);
  return e;
}

int main(int argc, char** argv) {
  g_sdRoot = argv[1];
  extern SdManager sd; sd.begin();
  static VaultManager v; v.begin();
  v.factoryReset();
  CHECK(v.setPin(FIRST_BOOT_PIN_SENTINEL, "2580"));
  v.loadFromSD("2580");
  CHECK(v.addEntry(mk("alpha", "one"), "2580"));
  CHECK(v.addEntry(mk("beta", "two"), "2580"));

  // failed writes leave RAM equal to the card
  g_sdWriteFail = true;
  CHECK(!v.addEntry(mk("gamma", "x"), "2580"));   CHECK(v.count() == 2);
  CHECK(!v.updateEntry(0, mk("alpha", "NEW"), "2580")); CHECK(!strcmp(v.entryAt(0).pass, "one"));
  CHECK(!v.deleteEntry(0, "2580"));               CHECK(v.count() == 2 && !strcmp(v.entryAt(0).site, "alpha"));
  g_sdWriteFail = false;
  v.loadFromSD("2580");
  CHECK(v.count() == 2 && !strcmp(v.entryAt(0).pass, "one"));

  // lock() must not keep the mutex: another task saves afterwards
  std::thread([] { v.lock(); }).join();
  std::thread([] { CHECK(v.updateEntry(0, mk("alpha", "after-lock"), "2580")); }).join();

  // updating a passkey keeps its private key
  char pub[200];
  CHECK(v.generateAndAddPasskey("example.com", "me", "Y3JlZDE", pub, sizeof pub));
  const int pk = v.count() - 1;
  char cred[128]; snprintf(cred, sizeof cred, "%s", v.entryAt(pk).credentialId);
  char pkFile[512]; snprintf(pkFile, sizeof pkFile, "%s", v.entryAt(pk).publicKey);
  VaultEntryRW renamed = mk("renamed", "", 4);          // as sent by a client: no key material
  CHECK(v.updateEntry(pk, renamed, "2580"));
  v.loadFromSD("2580");
  CHECK(!strcmp(v.entryAt(pk).credentialId, cred));
  CHECK(!strcmp(v.entryAt(pk).publicKey, pkFile));
  uint8_t hash[32] = {1, 2, 3}, sig[64];
  CHECK(v.signWithPasskey(cred, hash, sig));

  // a PIN that does not own the cached key must not open the vault (duress)
  v.loadFromSD("9999");
  CHECK(v.count() == 0);
  CHECK(v.lastLoadErrorStr()[0] != '\0');        // restore mode relies on this to reject a wrong PIN
  // ...and nothing may then overwrite the real file
  CHECK(!v.addEntry(mk("decoy", "d"), "9999"));
  CHECK(!v.saveToSD("9999"));
  v.loadFromSD("2580");
  CHECK(v.count() == 3);
  CHECK(v.lastLoadErrorStr()[0] == '\0');

  // vault.db lost mid-rewrite: the backup is used
  CHECK(v.saveToSD("2580"));
  CHECK(v.saveToSD("2580"));
  CHECK(SD.exists("/vault.bak") || SD.exists("/vault.db.bak"));
  SD.remove("/vault.db");
  v.clearCachedKey();
  v.loadFromSD("2580");
  CHECK(v.count() == 3);

  // after a PIN change the old PIN must not bring an old backup back
  CHECK(v.setPin("2580", "1357"));
  CHECK(!SD.exists("/vault.db.bak"));
  v.clearCachedKey(); v.loadFromSD("2580");
  CHECK(v.count() == 0);
  v.loadFromSD("1357");
  CHECK(v.count() == 3);
  CHECK(v.setPin("1357", "2580"));
  v.loadFromSD("2580");

  // CSV import keeps every site name in its own slot
  const char* csv = "site,user,pass,totp\nfirst,a,p1\nsecond,b,p2\nthird,c,p3\n";
  CHECK(v.importCSV(csv, "2580"));
  v.loadFromSD("2580");
  CHECK(v.count() == 3 && !strcmp(v.entryAt(1).site, "second") && !strcmp(v.entryAt(2).site, "third"));

  // 90-entry import then 20 password changes
  for (int i = v.count(); i < 90; i++) { char n[16]; snprintf(n, sizeof n, "s%d", i); if (!v.addEntry(mk(n, "p"), "2580")) { CHECK(false); break; } }
  for (int i = 0; i < 20; i++) { char p[16]; snprintf(p, sizeof p, "pw%d", i); CHECK(v.updateEntry(45, mk("s45", p), "2580")); }
  v.loadFromSD("2580");
  CHECK(v.count() == 90 && !strcmp(v.entryAt(45).pass, "pw19"));

  // lockout survives a reboot without becoming longer than its penalty
  g_millis = 3600000;                       // failed attempts after an hour of uptime
  for (int i = 0; i < 3; i++) v.incrementPinFailCount();
  g_millis = 5000;                          // reboot
  const uint32_t until = v.getPinLockUntil();
  CHECK(until > g_millis && until - g_millis <= 30000);

  printf("vault: %d passed, %d failed\n", g_pass, g_fail);
  return g_fail ? 1 : 0;
}
