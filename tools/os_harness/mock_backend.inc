// ── mock backend ─────────────────────────────────────────────────────────────
struct M {
  std::string site, user, pass, totp, url, notes, folder, cardholder, cardNumber, exp, cvv,
              firstName, lastName, email, phone, address, city, state, postal, country, ssn, passport, license;
  int type = 0; bool fav = false, del = false;
};
class Mock : public UxBackend {
public:
  std::vector<M> v;
  int fails = 0; int lockCalls = 0;
  bool ble = true;
  int batt = 72;
  bool restore = false;
  uint32_t lockMs = 0;
  Mock() {
    auto L = [&](const char* s, const char* u, const char* p, bool fav = false, const char* url = "", const char* totp = "", const char* notes = "", const char* folder = "") {
      M m; m.site = s; m.user = u; m.pass = p; m.fav = fav; m.url = url; m.totp = totp; m.notes = notes; m.folder = folder; v.push_back(m); };
    L("Amazon", "arjun.mehta@gmail.com", "Wk9#qLm2$vXe!8Zr", true, "https://amazon.in", "JBSWY3DPEHPK3PXP", "Prime account shared with family. Delivery address is the Bengaluru flat. Never save card here.", "Shopping");
    L("GitHub - personal account and organisation owner", "arjun-dev", "ghp_R7tQ2mXk9LpVd4WnBz8YcUe3HsJa6Fq1NxTg0KoM", true, "https://github.com/login", "GEZDGNBVGY3TQOJQ", "", "Work");
    L("Google", "arjun.mehta@gmail.com", "correct-horse-battery-staple", false, "https://accounts.google.com", "KRSXG5CTMVRXEZLU");
    L("Netflix", "family@mehta.in", "Nf!x2026#Stream", false, "https://netflix.com");
    L("Bank of Baroda NetBanking", "ARJUN0042", "Bk@rd4#2026!", true, "https://bobibanking.com", "", "Transaction password differs from login password.", "Finance");
    L("Slack", "arjun@startup.io", "s1ack-P@ssw0rd-9", false, "https://slack.com", "MFRGGZDFMZTWQ2LK");
    L("Zerodha Kite", "ZX1234", "K!te#Trade88", false, "https://kite.zerodha.com", "NBSWY3DPEB3W64TM");
    L("Swiggy", "9876543210", "Sw!ggy#Food77");
    L("LinkedIn", "arjun.mehta@gmail.com", "L!nk3d#Pro2026");
    L("Wi-Fi Home Router", "admin", "Rt#7731xKp");
    { M m; m.type = 1; m.site = "HDFC Credit Card"; m.cardholder = "ARJUN MEHTA"; m.cardNumber = "4111 1111 1111 4242"; m.exp = "09/29"; m.cvv = "318"; m.fav = true; v.push_back(m); }
    { M m; m.type = 1; m.site = "ICICI Amazon Pay"; m.cardholder = "ARJUN MEHTA"; m.cardNumber = "5500 0000 0000 0004"; m.exp = "03/28"; m.cvv = "902"; v.push_back(m); }
    { M m; m.type = 2; m.site = "Passport & ID"; m.firstName = "Arjun"; m.lastName = "Mehta"; m.email = "arjun.mehta@gmail.com"; m.phone = "+91 98765 43210";
      m.address = "14, 3rd Cross, Indiranagar"; m.city = "Bengaluru"; m.state = "KA"; m.postal = "560038"; m.country = "India"; m.passport = "Z1234567"; m.license = "KA05 20190012345"; v.push_back(m); }
    { M m; m.type = 3; m.site = "Server recovery codes"; m.notes = "ventuno-q root recovery: 7421-9983-1120\nbackup NAS: 5530-2291-8847\nDo not store this anywhere else. Rotate every 6 months or after any incident."; v.push_back(m); }
    { M m; m.type = 0; m.site = "Old Yahoo (deleted)"; m.user = "arjun_old"; m.pass = "oldpass"; m.del = true; v.push_back(m); }
  }
  UxClock now() override {
    UxClock c; int64_t u = os_utc_now(); if (u <= 0) return c;
    OsLocal l = os_local_from_seconds(u + (int64_t)tzMin * 60);
    c.valid = true; c.year = l.year; c.month = l.month; c.day = l.day; c.hour = l.hour; c.minute = l.minute; c.second = l.second; c.weekday = l.weekday; return c; }
  int batteryPercent() override { return batt; }
  bool charging() override { return false; }
  bool bleConnected() override { return ble && bleOn; }   // off drops the pairing too
  bool restoreMode() override { return restore; }
  UxUnlockResult unlock(const char* pin) override {
    printf("[mock] unlock(pin=%s)\n", pin);
    UxUnlockResult r;
    if (fails < 0) {}
    if (!strcmp(pin, "1234")) { r.status = UxUnlock::Ok; fails = 0; }
    else { r.status = UxUnlock::Wrong; r.fails = ++fails; }
    return r;
  }
  uint32_t lockoutRemainingMs() override { return lockMs; }
  void lockVault() override { lockCalls++; }
  int entryCount() override { return (int)v.size(); }
  bool entryAt(int i, UxEntry& o) override {
    if (i < 0 || i >= (int)v.size()) return false;
    M& m = v[i];
    o = UxEntry{m.site.c_str(), m.user.c_str(), m.pass.c_str(), m.totp.c_str(), (uint8_t)m.type, m.fav, m.del, m.url.c_str(), m.notes.c_str(),
      m.folder.c_str(), m.cardholder.c_str(), m.cardNumber.c_str(), m.exp.c_str(), m.cvv.c_str(), m.firstName.c_str(), m.lastName.c_str(),
      m.email.c_str(), m.phone.c_str(), m.address.c_str(), m.city.c_str(), m.state.c_str(), m.postal.c_str(), m.country.c_str(),
      m.ssn.c_str(), m.passport.c_str(), m.license.c_str()};
    return true;
  }
  bool totpCode(const UxEntry&, char out[8], int& left) override { strcpy(out, "482913"); left = 22 - (int)((g_os_ms / 1000) % 22); return true; }
  bool bleReadyToType() override { return ble; }
  bool typeText(const char* t, bool) override { printf("[mock] typeText(%s)\n", t); return true; }
  bool typeLogin(const UxEntry& e) override { printf("[mock] typeLogin(%s)\n", e.user); return true; }
  void beep(UxBeep) override {}

  // ── device / connection modes (control panel + settings) ──────────────────
  UxMode mode() override { return m; }
  bool setMode(UxMode w) override { printf("[mock] setMode(%d)\n", (int)w); m = w; return true; }
  UxBattery battery() override { UxBattery b; b.percent = batt; b.charging = false; b.usb = false; b.voltageMv = 3980; return b; }
  bool bleEnabled() override { return bleOn; }
  bool setBleEnabled(bool on) override { bleOn = on; if (!on) ble = false; return true; }
  bool time12h() override { return t12; }
  void setTime12h(bool on) override { t12 = on; }
  int tzOffsetMin() override { return tzMin; }
  bool setTzOffsetMin(int min) override { if (min < -840 || min > 840) return false; tzMin = min; return true; }
  uint32_t screenTimeoutMs() override { return timeoutMs; }
  void setScreenTimeoutMs(uint32_t ms) override { timeoutMs = ms; }
  int entryCountAll() override { int n = 0; for (auto& m : v) if (!m.del) n++; return n; }
  bool changePin(const char* o, const char* n) override {
    printf("[mock] changePin(old=%s new=%s) -> %s\n", o, n, !strcmp(o, "1234") ? "OK" : "WRONG");
    return !strcmp(o, "1234");
  }
  bool factoryReset() override { printf("[mock] factoryReset()\n"); return true; }
  const char* fwVersion() override { return "v9.20-v5.6"; }
  int brightness() override { return bright; }
  void setBrightness(int b) override { bright = b; }
  bool aodEnabled() override { return aod; }
  void setAodEnabled(bool on) override { aod = on; }
  uint8_t themeId() override { return theme; }
  bool setThemeId(uint8_t id) override { theme = id; if (id <= 3) ux_theme_set(id); return id <= 3; }
  uint32_t autoLockMs() override { return autoLock; }
  bool setAutoLockMs(uint32_t ms) override { autoLock = ms; return true; }
  bool hapticsEnabled() override { return hapt; }
  void setHapticsEnabled(bool on) override { hapt = on; }
  UxMode m = UxMode::BLE;
  bool bleOn = true, aod = true, hapt = true, t12 = false;
  int tzMin = 330;
  uint32_t timeoutMs = 15000;
  int bright = 176;
  uint8_t theme = 0;
  uint32_t autoLock = 60000;
};

