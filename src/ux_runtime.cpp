#include "ux_runtime.h"
#include "ux_backend.h"
#include "ux_port.h"
#include "ux_splash.h"
#include "os/os_config.h"
#include "ux_screens.h"
#include "ux_theme.h"
#include "ux_widgets.h"
#include <esp_heap_caps.h>
#include "board_config.h"
#include "mode_policy.h"
#include "board_i2c.h"
#include "vault_manager.h"
#include "rtc_manager.h"
#include "pmu_manager.h"
#include "ble_keyboard_manager.h"
#include "audio_manager.h"
#include "session_context.h"
#include "duress_manager.h"
#include "imu_manager.h"
#include "os/os_aod.h"
#include "os/os_power.h"
#include "button_manager.h"
#include "haptic_manager.h"
#include "totp_generator.h"
#include "power_manager.h"
#include "ap_mode_manager.h"
#include "serial_protocol.h"
#include "settings_manager.h"
#include <driver/gpio.h>
#include <esp_sleep.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <string>
#include <vector>
#if defined(OS_ENABLED) && OS_ENABLED
#include "os/os_port.h"
#include "os/shell.h"
#include "os/os_storage.h"
#include "os/os_security.h"
#include "os/os_time.h"
#include "os/os_events.h"
#include "os/voice_notes.h"
#include "os/music_player.h"
#include "os/os_chrome.h"
VlTransport* ventuno_ble_transport();      // services/ventuno_ble.cpp
MicSource*   os_mic_source();              // services/mic_es7210.cpp
#include "os/voice_engine_sr.h"
void         os_vault_lock_if_active();    // apps/app_vault.cpp
#endif
#include <string.h>

// ═══════════════════════════════════════════════════════════════════════════════
//  Real backend: forwards the UI's requests to the existing managers
// ═══════════════════════════════════════════════════════════════════════════════
namespace {

// Call right after creating a kernel overlay (busy / pairing / power-off) so that closing an app leaves it alone.
inline void keepOverlay() {
#if defined(OS_ENABLED) && OS_ENABLED
  os_overlay_mark_system_top();
#endif
}

VaultManager*       gVault   = nullptr;
RtcManager*         gRtc     = nullptr;
PmuManager*         gPmu     = nullptr;
BleKeyboardManager* gBle     = nullptr;
AudioManager*       gAudio   = nullptr;
SessionContext*     gSession = nullptr;
DuressManager*      gDuress  = nullptr;
ImuManager*         gImu     = nullptr;
ButtonManager*      gBtn     = nullptr;
SerialProtocol*     gSerial  = nullptr;
PowerManager        gPower;

bool gUnlocked = false;
UxMode gMode = UxMode::BLE;
bool gOnFace = false;                                 // the watch face is showing (WatchOS; sampled with the UI tick)
bool gPwrLockOwed = false;                            // PWR in Dashboard: lock when USB or the Dashboard goes away

// ── deferred mode switch state machine (mirrors UiController::processModeSwitch) ──
enum class ModeSwitch : uint8_t { IDLE, TEARDOWN_OLD, INIT_NEW };
ModeSwitch gModeState = ModeSwitch::IDLE;
// v6.1: Bluetooth on/off is applied by the main loop, not inside the tap handler.
// NimBLEDevice::deinit()/init() take 100-1000+ ms (deinit waits for a connected
// peer to drop); doing that inside the tile's tap froze the UI with the LVGL
// lock held. The tap now only records the wish; uxRuntimeTick() does the work.
static char gOffReport[48] = "";
static bool gBrightDirty = false;
static uint32_t gBrightSaveAt = 0;
static bool gBleWanted = true;
static bool gBlePending = false;
static UxMode gModeQueued = UxMode::BLE;      // mode requested while a switch was already running
static bool   gModeQueuedValid = false;
UxMode gModePending = UxMode::BLE;
uint32_t gModeSwitchStart = 0;
static UxMode gModePrev = UxMode::BLE;        // what was running before the switch: where a failed start returns to
static bool   gModeFellBack = false;
static uint32_t gModeSwitches = 0;

// Serial record of internal RAM around every switch (compare "start" lines across on/off cycles).
static void logModeHeap(const char* stage) {
  Serial.printf("[MODE] #%lu %s: internal free=%u largest=%u min-ever=%u\n", (unsigned long)gModeSwitches, stage,
                (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
                (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL));
}

int  gBrightness = PANEL_BRIGHTNESS;
bool gAodPref = true;                                 // AOD on by default (Settings can disable)
bool gTime12h = false;                                // 24-hour clock by default; Settings can switch
int  gTzOffsetMin = UX_TZ_OFFSET_MIN;                 // display offset from UTC (Settings > Time zone)
uint32_t gScreenTimeoutMs = SCREEN_DIM_MS;            // idle -> DIM delay (Settings > Screen timeout)
uint32_t gLastUserAction = 0;                         // OUR interaction tracker (see note in tick)

static void os_wipe(void* p, size_t n) { volatile uint8_t* v = (volatile uint8_t*)p; while (n--) *v++ = 0; }

// Bluetooth typing is queued here and executed from loop() (typing blocks ~16 ms per character
// and must not stall the UI task).
struct Step { int kind; std::string text; };      // 0 = text, 1 = Tab, 2 = Enter
std::vector<Step> gJobs;
SemaphoreHandle_t gJobsMtx = nullptr;

void wipeText(std::string& t) { if (!t.empty()) os_wipe(&t[0], t.size()); }

void queueSteps(std::vector<Step>& steps) {
  if (gJobsMtx) {
    xSemaphoreTake(gJobsMtx, portMAX_DELAY);
    gJobs.reserve(gJobs.size() + steps.size());          // no reallocation that would strand copies
    for (const Step& s : steps) gJobs.push_back(s);
    xSemaphoreGive(gJobsMtx);
  }
  for (Step& s : steps) wipeText(s.text);                // the caller's copies of the secrets
}

// days since 1970-01-01 -> civil date (Howard Hinnant's algorithm)
void civilFromDays(int32_t z, int& y, int& m, int& d) {
  z += 719468;
  int32_t era = (z >= 0 ? z : z - 146096) / 146097;
  uint32_t doe = (uint32_t)(z - era * 146097);
  uint32_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  y = (int)yoe + era * 400;
  uint32_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  uint32_t mp = (5 * doy + 2) / 153;
  d = (int)(doy - (153 * mp + 2) / 5 + 1);
  m = (int)(mp < 10 ? mp + 3 : mp - 9);
  if (m <= 2) y++;
}

// Wipe the derived vault key on lock (clearCachedKey takes the vault's write mutex itself).
static bool gKeyWipePending = false;
static void wipeVaultKey() { gKeyWipePending = false; gVault->clearCachedKey(); }

class UxBackendReal : public UxBackend {
public:
  // ── status ──
  UxClock now() override {
    uint32_t t = millis();
    if (t - _clockAt >= 500 || _clockAt == 0) {            // the RTC is read at most twice a second
      _clockAt = t;
      _epoch = gRtc->unixEpoch();
      UxClock c;
      c.valid = gRtc->isOK() && _epoch >= SANE_EPOCH;
      if (c.valid) {
        // The RTC holds UTC (TOTP needs that). Show LOCAL time: UTC + the
        // user's time-zone offset (Settings > Time zone; default UX_TZ_OFFSET_MIN).
        // Both the big clock, the lock screen and the title-bar time come through
        // here, so every clock on the device is guaranteed to agree with each other.
        int64_t local = (int64_t)_epoch + (int64_t)gTzOffsetMin * 60;
        int32_t days = (int32_t)(local / 86400);
        uint32_t sod = (uint32_t)(local % 86400);
        c.hour = sod / 3600; c.minute = (sod % 3600) / 60; c.second = sod % 60;
        civilFromDays(days, c.year, c.month, c.day);
        c.weekday = (int)((days % 7 + 11) % 7);             // 1970-01-01 was a Thursday
      }
      _clock = c;
    }
    return _clock;
  }
  uint32_t epoch() { now(); return _epoch; }

  int batteryPercent() override { refreshBattery(); return _pct; }
  bool charging() override { refreshBattery(); return _chg; }
  bool bleConnected() override { return gBle->isConnected(); }

  // ── lock screen ──
  bool restoreMode() override { return gVault->isFirstBoot() && gVault->vaultFileExists(); }

  UxUnlockResult unlock(const char* pin) override {
    UxUnlockResult r;
    if (gVault->isPinLocked()) { r.status = UxUnlock::Locked; r.lockMs = lockoutRemainingMs(); return r; }

    // PIN not stored yet but a vault file exists (e.g. after erase_flash): the vault itself is the check.
    if (gVault->isFirstBoot()) {
      if (!gVault->vaultFileExists()) { r.status = UxUnlock::Error; r.error = "SD card not ready"; return r; }
      gVault->loadFromSD(pin);
      if (gVault->lastLoadErrorStr()[0] != '\0') return wrong(r);
      gVault->resetPinFailCount();
      gVault->completeFirstBoot(pin);
      return ok(r, pin, false);
    }

    if (gVault->verifyPin(pin)) {
      gVault->resetPinFailCount();
      gVault->loadFromSD(pin);
      return ok(r, pin, true);
    }
    // duress PIN: opens a decoy/wipes per the duress manager's own configuration
    if (gDuress->isConfigured() && gDuress->verify(pin, (int)strlen(pin))) {
      gVault->loadFromSD(pin);
      return ok(r, pin, false);
    }
    return wrong(r);
  }

  uint32_t lockoutRemainingMs() override {
    if (!gVault->isPinLocked()) return 0;
    uint32_t until = gVault->getPinLockUntil(), t = millis();
    return until > t ? until - t : 0;
  }

  void lockVault() override {
    // A locked vault serves nothing: end Dashboard / AP too (the Vault app's destroy() already asks for this on
    // WatchOS; the vault-only build had no such path and left the mode running with no page).
    if (gMode != UxMode::BLE || gModeState != ModeSwitch::IDLE) setMode(UxMode::BLE);
    // While the web/USB modes are up (or switching) they may still be writing with the cached key, and the session PIN
    // cleared below cannot re-derive it: wipe once we are back in plain BLE mode.
    if (gMode == UxMode::BLE && gModeState == ModeSwitch::IDLE) wipeVaultKey();
    else gKeyWipePending = true;
    gVault->lock();
    gSession->clear();
    gUnlocked = false;
  }

  // ── vault ──
  int entryCount() override { return gVault->count(); }
  bool entryAt(int idx, UxEntry& o) override {
    if (idx < 0 || idx >= gVault->count()) return false;
    VaultEntry e = gVault->entryAt(idx);
    auto s = [](const char* p) { return p ? p : ""; };
    o.site = s(e.site); o.user = s(e.user); o.pass = s(e.pass); o.totp = s(e.totp);
    o.type = e.type; o.favorite = e.favorite; o.deleted = e.deleted;
    o.url = s(e.url); o.notes = s(e.notes); o.folder = s(e.folder);
    o.cardholder = s(e.cardholder); o.cardNumber = s(e.cardNumber); o.exp = s(e.exp); o.cvv = s(e.cvv);
    o.firstName = s(e.firstName); o.lastName = s(e.lastName); o.email = s(e.email); o.phone = s(e.phone);
    o.address = s(e.address); o.city = s(e.city); o.state = s(e.state); o.postal = s(e.postal); o.country = s(e.country);
    o.ssn = s(e.ssn); o.passport = s(e.passport); o.license = s(e.license);
    if (o.type > 3) o.type = 0;                              // passkeys are listed as logins for now
    return true;
  }
  bool totpCode(const UxEntry& e, char out[8], int& secondsLeft) override {
    uint32_t ep = epoch();
    if (!gRtc->isOK() || ep < SANE_EPOCH || !e.totp[0]) return false;
    char code[8] = {0};
    TotpGenerator::generate(e.totp, ep, code);               // 6 digits + NUL
    if (!code[0]) return false;
    memcpy(out, code, 8);
    secondsLeft = 30 - (int)(ep % 30);
    return true;
  }

  // ── typing over Bluetooth (executed later from loop()) ──
  bool bleReadyToType() override { return gBle->keyboardReady(); }
  bool typeText(const char* text, bool pressEnter) override {
    if (!gBle->keyboardReady()) { gBle->logLinks(); return false; }
    std::vector<Step> v; v.push_back({0, text});
    if (pressEnter) v.push_back({2, ""});
    queueSteps(v);
    return true;
  }
  bool typeLogin(const UxEntry& e) override {
    if (!gBle->keyboardReady()) { gBle->logLinks(); return false; }
    std::vector<Step> v;
    if (e.user[0]) { v.push_back({0, e.user}); v.push_back({1, ""}); }
    v.push_back({0, e.pass}); v.push_back({2, ""});
    queueSteps(v);
    return true;
  }

  void beep(UxBeep k) override {
    switch (k) {
      case UxBeep::Tick:  gAudio->play(Tone::KEY_TICK); break;
      case UxBeep::Ok:    gAudio->play(Tone::UNLOCK);   break;
      case UxBeep::Error: gAudio->play(Tone::ERROR);    break;
      case UxBeep::Lock:  gAudio->play(Tone::LOCK);     break;
    }
  }

  // ── device / connection modes ────────────────────────────────────────────
  // setMode() only RECORDS the request, exactly like the original UI's
  // handleModeMenuTouch() (_modePendingSwitch + _modeSwitchState). The actual
  // teardown/init runs from uxRuntimeTick() -> processModeSwitch() as the same
  // deferred two-step state machine (TEARDOWN_OLD -> INIT_NEW, one loop apart)
  // that fixed the original mode-switch crashes: teardown + init in one
  // synchronous call let the old mode's background tasks (SoftAP, serial
  // protocol) overlap the new mode's init and crash the firmware.
  UxMode mode() override { return gMode; }

  bool setMode(UxMode m) override {
    if (gModeState != ModeSwitch::IDLE) {                  // a switch is in flight:
      modeQueueRequest(m, gModePending, gModeQueued, gModeQueuedValid);   // applied when idle
      return true;
    }
    if (m == gMode) return true;
    gModePending = m;
    gModeState = ModeSwitch::TEARDOWN_OLD;
    gModeSwitchStart = millis();
    return true;                                           // "accepted"; tick() completes it
  }

  UxBattery battery() override {
    refreshBattery();
    UxBattery b;
    b.percent = _pct; b.charging = _chg;
    b.usb = gPmu->isOK() && gPmu->vbusPresent();
    b.voltageMv = gPmu->isOK() ? gPmu->getBatteryMv() : 0;
    return b;
  }

  bool bleEnabled() override { return gBleWanted; }
  bool bleBusy() override { return gBlePending || osRadio.starting() || gBle->resumeBusy(); }
  const char* lastPowerOff() override { return gOffReport; }
  bool setBleEnabled(bool on) override {
    if (on == gBleWanted && !gBlePending) return true;
    // Not allowed to fight the mode switcher for the radio: refuse while an
    // AP/Dashboard transition is in flight or AP mode owns the radio.
    if (gModeState != ModeSwitch::IDLE || gMode == UxMode::AP) return false;
    if (gMode == UxMode::DASHBOARD) return false;           // Bluetooth is released while the USB dashboard runs (RAM)
    gBleWanted = on;                                        // UI shows the new state immediately
    gBlePending = true;                                     // the radio follows from uxRuntimeTick()
    return true;
  }

  int brightness() override { return gBrightness; }
  void setBrightness(int b) override {
    if (b < 8) b = 8; if (b > 255) b = 255;
    gBrightness = b;
    ux_port_screen()->setBrightness((uint8_t)b);     // applied instantly
    // v6.1: persisted ~0.7 s AFTER the last change (uxRuntimeTick). It used to write
    // NVS (flash) on EVERY slider event while dragging — dozens of flash writes per
    // swipe, each one stalling the UI for several ms (and wearing the flash).
    gBrightSaveAt = millis() + 700; gBrightDirty = true;
  }

  bool aodEnabled() override { return gAodPref; }
  void setAodEnabled(bool on) override {
    gAodPref = on;
    settingsMgr.setBool("ux_aod", on);
  }

  uint8_t themeId() override { return gVault->getThemeId(); }
  bool setThemeId(uint8_t id) override {
    if (id > 3) return false;                           // 0..3 (Sunlight restored)
    ux_theme_set(id);
    gVault->setThemeId(id);                 // persists to NVS
    return true;
  }

  uint32_t autoLockMs() override { return gVault->getAutoLockMs(); }
  bool setAutoLockMs(uint32_t ms) override { gVault->setAutoLockMs(ms); return true; }

  bool hapticsEnabled() override { return haptics.enabled(); }
  void setHapticsEnabled(bool on) override {
    haptics.setEnabled(on);
    settingsMgr.setBool("ux_haptics", on);
  }

  // ── v5.6 settings: 12/24-hour clock, time zone, screen timeout ──────────
  bool time12h() override { return gTime12h; }
  void setTime12h(bool on) override {
    gTime12h = on;
    settingsMgr.setBool("ux_time12h", on);
    ux_status_refresh_all();                           // every visible clock updates right away
  }
  int tzOffsetMin() override { return gTzOffsetMin; }
  bool setTzOffsetMin(int min) override {
    if (min < -14 * 60 || min > 14 * 60) return false;
    gTzOffsetMin = min;
    settingsMgr.setInt("ux_tzmin", min);
#if defined(OS_ENABLED) && OS_ENABLED
    os_time_set_tz_minutes(min); os_events_post(OS_EV_SETTINGS_CHANGED);
#endif
    ux_status_refresh_all();
    return true;
  }
  uint32_t screenTimeoutMs() override { return gScreenTimeoutMs; }
  void setScreenTimeoutMs(uint32_t ms) override {
    if (ms < 5000) ms = 5000;
    gScreenTimeoutMs = ms;
    settingsMgr.setInt("ux_timeout", (int32_t)ms);
    gPower.setScreenTimeout(ms);                       // the power manager enforces it immediately
  }

  // ── vault maintenance (About / Factory reset / Change PIN) ──────────────
  int entryCountAll() override { return gVault->count(); }
  bool changePin(const char* oldPin, const char* newPin) override {
    // VaultManager::setPin re-verifies the old PIN, re-keys the KDF and
    // rewrites the SD-card file. UI callers wipe their PIN buffers after.
    bool okc = gVault->setPin(oldPin, newPin);
    if (okc) gSession->setPin(newPin);                 // session context follows the new PIN
    return okc;
  }
  bool factoryReset() override {
    gVault->factoryReset();                            // wipes the SD-card vault
    gSession->clear();
    gUnlocked = false;
    return true;
  }

  const char* fwVersion() override { return "7.4"; }

private:
  uint32_t _clockAt = 0, _epoch = 0;
  UxClock _clock;
  uint32_t _battAt = 0;
  int _pct = 0;
  bool _chg = false;

  void refreshBattery() {
    uint32_t t = millis();
    if (_battAt != 0 && t - _battAt < 5000) return;          // the estimator expects ~5 s between calls
    _battAt = t;
    if (gPmu->isOK()) { _pct = gPmu->getBatteryPercent(); _chg = gPmu->isCharging(); }
  }
  UxUnlockResult wrong(UxUnlockResult& r) {
    gVault->incrementPinFailCount();
    if (gVault->isPinLocked()) { r.status = UxUnlock::Locked; r.lockMs = lockoutRemainingMs(); }
    else { r.status = UxUnlock::Wrong; r.fails = gVault->getPinFailCount(); }
    return r;
  }
  UxUnlockResult ok(UxUnlockResult& r, const char* pin, bool warnOnLoadError) {
    gSession->setPin(pin);
    gKeyWipePending = false; gUnlocked = true;
    r.status = UxUnlock::Ok;
    if (warnOnLoadError && gVault->lastLoadErrorStr()[0] != '\0') r.error = gVault->lastLoadErrorStr();
    return r;
  }
};

UxBackendReal gBackend;

// ── power off through the PMU (all rails), with deep sleep only as a fallback ──
// v6.5: after a deliberate sleep / power-off the SAME press that caused it must not wake the
// screen again. The wake poll treats "PWR held" as a wake source, so a 5 s power-off hold
// blacked the screen and then, with the button still down, woke it again (sometimes it stayed
// dark, if you happened to let go first). While this is set the screen stays off until every
// wake source (PWR, BOOT, touch) has been RELEASED for 250 ms.
static bool     gWakeBlock = false;
static uint32_t gWakeBlockClearSince = 0;
static void armWakeBlock() { gWakeBlock = true; gWakeBlockClearSince = 0; }
static bool anyWakeSourceHeld() {
  return digitalRead(PWR_PIN) == HIGH || digitalRead(BOOT_PIN) == LOW ||
         gBtn->okActive() || gBtn->touchActive() || ux_port_screen()->touchDown();
}

void powerOffNow(const char* caption = "Locking your vault...") {
  Serial.println("[UX] power off requested");
#if defined(OS_ENABLED) && OS_ENABLED
  voiceNotes.stopRecording();                              // close the .pcm and switch the mics off
  musicPlayer.stop();                                      // the player task closes the file and the amplifier
#endif
  haptics.stop();                                          // a ringing alert must not outlive the power-off
  haptics.play(UxHaptic::Lock);
  gAudio->play(Tone::LOCK);
  ux_port_lock(); ux_show_power_off(caption); keepOverlay(); ux_port_unlock();
  delay(600);                                              // the LVGL task draws it; let the user read it

  // Secrets are wiped in every case.
  wipeVaultKey(); gSession->clear();

  // USB / charger present: the AXP2101 CANNOT stay off (VBUS restarts it) and deep sleep looked
  // like a frozen watch. Do a STANDBY: vault locked, screen off, normal touch/button wake.
  // Radios are left alone here (no Bluetooth teardown needed, nothing to restart).
  if (gPmu->vbusPresent()) {
    Serial.println("[UX] USB present: standby instead of PMU power-off");
    settingsMgr.setInt("off_pct", gPmu->getBatteryPercent());
    settingsMgr.setInt("off_mv", gPmu->getBatteryMv());
    settingsMgr.setInt("off_how", 2);                      // 2 = standby (USB present)
    ux_port_lock(); ux_hide_power_off(); ux_app_lock(); ux_port_unlock();
    armWakeBlock();                                        // the finger/button still holding must not wake it again
    gPower.forceOff();                                     // panel off; a NEW touch/BOOT/PWR press wakes to the lock screen
    return;
  }

  // On battery. ORDER MATTERS (v6.6):
  //  1. black out the panel at once -> the user sees "Powering off" then BLACK, always, however
  //     long the teardown below takes (it used to run behind the message and sometimes dragged);
  //  2. stop the radios / remember the battery with the screen already dark;
  //  3. wait until the PWR key is RELEASED, then cut power. The AXP2101 turns itself straight
  //     back on if its PWR key is still pressed when it goes off. The key is held ~5 s to trigger
  //     power-off and the teardown takes a second or two, so whether it stayed off depended on
  //     whether you let go in time ("sometimes it won't black out, I have to hold again").
  ux_port_screen()->sleepPanel();
  digitalWrite(PA_CTRL, LOW);

  gBle->cancelPairing();
  if (gMode == UxMode::DASHBOARD) { gSerial->teardownSecureSession(); gSerial->end(); }
  if (gMode == UxMode::AP) APModeManager::getInstance().stop();
  gBle->end();

  settingsMgr.setInt("off_pct", gPmu->getBatteryPercent());
  settingsMgr.setInt("off_mv", gPmu->getBatteryMv());
  settingsMgr.setInt("off_how", 0);                        // 0 = PMU shutdown attempted

  {
    uint32_t t0 = millis();
    while (digitalRead(PWR_PIN) == HIGH && (uint32_t)(millis() - t0) < 12000) delay(20);   // (the PMU's own 6 s key-hold cut-off still applies)
    delay(300);                                            // let the key line settle before the PMU reads it
  }
  gPmu->powerOff();                                        // returns only if the PMU refused

  // FALLBACK (PMU refused): deep sleep with the lowest draw we can reach.
  Serial.println("[UX] PMU did not power off - deep sleep fallback");
  settingsMgr.setInt("off_how", 1);                        // 1 = deep sleep (rails stay on -> drains)
  gAudio->service();
  i2cWriteReg(FT3168_I2C_ADDR, 0xA5, 0x03);                // touch controller -> hibernate
  gpio_set_level((gpio_num_t)PA_CTRL, 0);
  gpio_hold_en((gpio_num_t)PA_CTRL);
  gpio_deep_sleep_hold_en();
  esp_sleep_enable_ext0_wakeup(GPIO_NUM_0, 0);
  esp_deep_sleep_start();
}

// Below about 3.4 V the panel starts to glitch while the PMU (3.1 V) still keeps the watch running.
static void lowBatteryGuard(uint32_t now) {
  static uint32_t next = 5000;
  static uint8_t low = 0;
  static bool warned = false;
  if ((int32_t)(now - next) < 0 || !gPmu->isOK()) return;
  next = now + 10000;
  if (gPmu->vbusPresent()) { low = 0; warned = false; return; }
  const uint16_t mv = gPmu->getBatteryMv();
  if (!mv) return;                                         // no battery / no trustworthy reading
  low = mv <= LOW_BATT_OFF_MV ? low + 1 : 0;               // 30 s in a row: a short load dip does not count
  if (low >= 3) { low = 0; gPower.noteActivity(); powerOffNow("Battery low. Charge me."); return; }
  if (!warned && gPmu->getBatteryPercent() <= LOW_BATT_WARN_PCT) {
    warned = true;
    gPower.keepAwake();
    ux_port_lock(); ux_toast("Battery low", UX_TOAST_ERROR); ux_port_unlock();
    haptics.play(UxHaptic::Error);
  }
}

void drainTypeJobs() {
  if (!gJobsMtx) return;
  std::vector<Step> local;
  xSemaphoreTake(gJobsMtx, portMAX_DELAY);
  local.swap(gJobs);
  xSemaphoreGive(gJobsMtx);
  for (Step& s : local) {
    if (s.kind == 0) gBle->typeString(s.text.c_str());
    else if (s.kind == 1) gBle->sendTab();
    else gBle->sendEnter();
    wipeText(s.text);                                        // do not leave secrets in freed heap
  }
}

void onPairCancel() { gBle->cancelPairing(); }
void onPairConfirm() { gBle->confirmPairing(); }

}  // namespace

// ═══════════════════════════════════════════════════════════════════════════════
//  public entry points
// ═══════════════════════════════════════════════════════════════════════════════
bool uxRuntimeInitDisplay() { return ux_port_begin(); }

void uxRuntimeBegin(VaultManager& vault, RtcManager& rtc, PmuManager& pmu, BleKeyboardManager& ble,
                    AudioManager& audio, SessionContext& session, DuressManager& duress,
                    ImuManager& imu, ButtonManager& btn, SerialProtocol& serialProto) {
  gVault = &vault; gRtc = &rtc; gPmu = &pmu; gBle = &ble; gAudio = &audio;
  gBle->requirePairConfirm(OS_CFG_LINK_REQUIRE_MITM);      // the pairing screen has a Pair button
  gSession = &session; gDuress = &duress; gImu = &imu; gBtn = &btn; gSerial = &serialProto;
  gJobsMtx = xSemaphoreCreateMutex();

  haptics.begin();
  haptics.setEnabled(settingsMgr.getBool("ux_haptics", true));
  gAodPref = settingsMgr.getBool("ux_aod", false);
  gTime12h = settingsMgr.getBool("ux_time12h", false);
  gTzOffsetMin = (int)settingsMgr.getInt("ux_tzmin", UX_TZ_OFFSET_MIN);
  if (gTzOffsetMin < -14 * 60 || gTzOffsetMin > 14 * 60) gTzOffsetMin = UX_TZ_OFFSET_MIN;
  gScreenTimeoutMs = (uint32_t)settingsMgr.getInt("ux_timeout", (int32_t)SCREEN_DIM_MS);
  if (gScreenTimeoutMs < 5000) gScreenTimeoutMs = 5000;
  gPower.setScreenTimeout(gScreenTimeoutMs);

  // Fresh flash with no vault on the SD card: create an empty vault under the default PIN
  // (change it in Settings). If a vault file exists the lock screen asks for ITS PIN instead.
  if (vault.isFirstBoot() && !vault.vaultFileExists()) {
    vault.factoryReset();
    if (vault.setPin(FIRST_BOOT_PIN_SENTINEL, DEFAULT_PIN)) vault.completeFirstBoot(DEFAULT_PIN);
  }

  // Brightness is the user's choice, persisted: load it once here and let the
  // power manager un-dim back to THIS value. v5.7: this actually persists now
  // — the ux_bright NVS key was never registered in SettingsManager before,
  // so every setInt("ux_bright") silently failed and each boot fell back to
  // PANEL_BRIGHTNESS (the "brightness resets every time" bug).
  gBrightness = settingsMgr.getInt("ux_bright", PANEL_BRIGHTNESS);
  if (gBrightness < 8) gBrightness = 8;
  if (gBrightness > 255) gBrightness = 255;
  gPower.begin(ux_port_screen(), &pmu);
  gPower.setUserBrightnessFn([]() { return (uint8_t)gBrightness; });
  ux_port_screen()->setBrightness((uint8_t)gBrightness);

  ux_splash_wait_intro();                          // the lock below would freeze the animation
  ux_port_lock();
  ux_set_backend(&gBackend);
  ux_theme_init(vault.getThemeId());
#if defined(OS_ENABLED) && OS_ENABLED
  {
    // WatchOS: storage roots, the RTC as the one UTC source, then boot the kernel + shell instead of the bare lock page.
    os_fs_set_root("/littlefs"); os_fs_set_sd_root("/sd");
    os_set_utc_source([]() -> int64_t { return (gRtc && gRtc->isOK()) ? (int64_t)gRtc->unixEpoch() : 0; });
    OsBootCfg oc{};
    oc.linkTransport = ventuno_ble_transport();
    oc.mic = os_mic_source();
    oc.fwVersion = "7.4";
    oc.hooks.wakeScreen = []() { gPower.keepAwake(); };          // leaves the AOD through the power state machine
    oc.hooks.keepAwake  = []() { gPower.keepAwake(); gLastUserAction = millis(); };
    oc.hooks.faceVisible = []() { return os_aod_active() ? !os_aod_steady() : !gPower.screenOff(); };
    oc.hooks.writeUtc   = [](int64_t utc) { if (gRtc && utc > 1704067200) gRtc->writeFromEpoch((uint32_t)utc); };
    os_boot(oc);
    unlockChain.setVoiceEngine(os_voice_engine());             // used only when OS_CFG_UNLOCK_VOICE=1
  }
#else
  ux_app_start();
#endif
  {
    OsAodHooks ah{};
    ah.setBrightness = [](uint8_t b) { ux_port_screen()->setBrightness(b); };
    ah.panelBrightness = []() { return gPower.aodStartBrightness(); };
    ah.userBrightness = []() { return (uint8_t)gBrightness; };
#if defined(OS_ENABLED) && OS_ENABLED
    ah.dialShowing = os_face_dial_showing;
    ah.setFaceShift = os_face_set_shift;
#endif
    os_aod_set_hooks(ah);
  }
  ux_splash_finish();
  ux_port_unlock();
  Serial.println("[UX] lock screen up (portrait, 60 Hz pipeline)");
}

void uxRuntimeNoteActivity() { gLastUserAction = millis(); }

// ═════════════════════════════════════════════════════════════════════════════
//  Mode switch (v6.4) — now a function of its own, called FIRST in uxRuntimeTick(),
//  exactly like the original UiController::tick(): "DEFERRED MODE SWITCH — MUST be
//  first thing in tick()". It used to sit at the BOTTOM of the tick, after the
//  screen-off / swallowed-touch / short-tap early returns, so a transition could stall
//  (-> "Mode switch busy" forever) whenever one of those returns was taken.
//  Returns true while a transition is in flight (the caller then skips everything else).
// ═════════════════════════════════════════════════════════════════════════════
static void showStopping(UxMode prev) {
  if (prev == UxMode::AP)        { ux_busy_show(UX_I_GLOBE, "Stopping AP mode"); keepOverlay(); }
  else if (prev == UxMode::DASHBOARD) { ux_busy_show(UX_I_KEYBOARD, "Stopping Dashboard"); keepOverlay(); }
}

// Show the error and go back to the mode that was running before (or Bluetooth if that fails too).
static bool modeStartFailed(const char* why) {
  const UxMode next = modeAfterFailure(gModePrev, gModePending, UxMode::BLE, gModeFellBack);
  logModeHeap(why);
  ux_port_lock(); ux_busy_hide(); ux_toast(why, UX_TOAST_ERROR); ux_port_unlock();
  haptics.play(UxHaptic::Error);
  gMode = UxMode::BLE;
  gModeFellBack = true;
  gModePending = next;
  gModeState = next == UxMode::BLE ? ModeSwitch::IDLE : ModeSwitch::INIT_NEW;
  return true;
}

static bool processModeSwitch() {
  // A request that arrived while a switch was running is applied as soon as we are idle
  // (it used to be rejected with a "Mode switch busy" toast).
  if (gModeState == ModeSwitch::IDLE && gModeQueuedValid) {
    gModeQueuedValid = false;
    if (gModeQueued != gMode) {
      gModePending = gModeQueued;
      gModeState = ModeSwitch::TEARDOWN_OLD;
      gModeSwitchStart = millis();
    }
  }
  if (gModeState == ModeSwitch::IDLE) return false;

  // Two steps, one loop() iteration apart, so the old mode's background tasks
  // (SoftAP teardown, serial protocol) finish before the new mode initialises.
  // gMode doubles as the original _hidMode: it is temporarily set to BLE during
  // the gap so the tick() calls below stop servicing the old mode.
  if (gModeState == ModeSwitch::TEARDOWN_OLD) {
    UxMode prevMode = gMode;
    gModePrev = prevMode; gModeFellBack = false;
    gModeSwitches++; logModeHeap("start");
    if (prevMode != UxMode::BLE && (millis() - gModeSwitchStart) < 1000) {
      ux_port_lock(); showStopping(prevMode); ux_port_unlock();
      delay(150);                                      // let the LVGL task draw it before the slow stop()
    }

    // Step 1: tear down the old mode.
    if (prevMode == UxMode::DASHBOARD) {
      gSerial->teardownSecureSession();
      gSerial->end();
      Serial.setTxTimeoutMs(2);
      osRadio.release(OsRadioUser::Dashboard);         // give Bluetooth back (honours the user's on/off wish)
      // (F6, as in the original: do NOT clear gSession here — the user may
      // re-enter Dashboard Mode; the session PIN is cleared on lock only.)
    }
    if (prevMode == UxMode::AP) {
      // stop() tears the SoftAP/webserver down and restores BLE itself
      // (restoreBLE -> ble->resume()); never call ble->end()/resume() here.
      { uint32_t t0 = millis(); APModeManager::getInstance().stop();
        Serial.printf("[UX] AP stop() took %u ms\n", (unsigned)(millis() - t0)); }
    }

    // Neutral state: BLE mode has no tick() activity, so nothing from the old
    // mode is serviced during the gap.
    gMode = UxMode::BLE;
    logModeHeap("old mode stopped");

    // Safety timeout: abort a stuck transition.
    if (millis() - gModeSwitchStart > 20000) {      // was 5 s: AP stop() + BLE restart legitimately takes longer here, and an abort silently dropped the next mode
      gModeState = ModeSwitch::IDLE;
      gModePending = UxMode::BLE;
      ux_port_lock(); ux_busy_hide(); ux_toast("Mode switch timed out", UX_TOAST_ERROR); ux_port_unlock();
      return true;
    }

    // Advance: the next tick() iteration initialises the new mode.
    gModeState = ModeSwitch::INIT_NEW;
    return true;
  }

  if (gModeState == ModeSwitch::INIT_NEW) {
    // Step 2: initialise the new mode (old mode fully torn down by now).

    if (gModePending == UxMode::DASHBOARD) {
      ux_port_lock(); ux_busy_show(UX_I_KEYBOARD, "Starting Dashboard mode"); keepOverlay(); ux_port_unlock();
      delay(150);                                      // let the LVGL task put the card on screen before the slow work
      // Dashboard is USB-only. The protocol REFUSES a handshake below 15 KB of internal
      // heap and a vault save below 30 KB (serial_protocol.cpp, unchanged/byte-identical);
      // with the Bluetooth stack up this build idles below that, which is the
      // "device low on memory" error. Release the BLE stack for the session.
      bool ok = osRadio.acquire(OsRadioUser::Dashboard);
      if (ok) Serial.setTxTimeoutMs(100);              // the dashboard protocol must not lose bytes
      if (ok) ok = gSerial->begin(*gVault, gSession);  // starts secure USB-CDC + generates the code
      if (!ok) { Serial.setTxTimeoutMs(2); osRadio.release(OsRadioUser::Dashboard); return modeStartFailed("Dashboard failed to start"); }
      gMode = UxMode::DASHBOARD;
      gModeState = ModeSwitch::IDLE;
      logModeHeap("Dashboard up");
      ux_port_lock(); ux_busy_hide(); ux_modeinfo_show(UxMode::DASHBOARD); ux_port_unlock();   // -> DASHBOARD_CODE screen
      return true;
    }

    if (gModePending == UxMode::AP) {
      ux_port_lock(); ux_busy_show(UX_I_GLOBE, "Starting AP mode"); keepOverlay(); ux_port_unlock();
      delay(150);                                      // let the LVGL task put the card on screen before the slow work
      if (!APModeManager::getInstance().start(gVault, gSession, gBle))   // suspends BLE itself
        return modeStartFailed("AP mode failed to start");
      gMode = UxMode::AP;
      gModeState = ModeSwitch::IDLE;
      logModeHeap("AP up");
      ux_port_lock(); ux_busy_hide(); ux_modeinfo_show(UxMode::AP); ux_port_unlock();   // -> AP_INFO screen
      return true;
    }

    // Entering BLE mode (from Dashboard or AP — already torn down above).
    gMode = UxMode::BLE;
    gModePending = UxMode::BLE;
    gModeState = ModeSwitch::IDLE;
    ux_port_lock(); ux_busy_hide(); ux_toast("Bluetooth mode", UX_TOAST_OK); ux_port_unlock();
    return true;
  }
  return false;
}

void uxRuntimeTick() {
  static uint32_t lastBtn = 0;
  static bool swallowBtn = false, pairShown = false;
  uint32_t now = millis();
#if defined(OS_ENABLED) && OS_ENABLED
  // WatchOS kernel: runs EVERY pass, even with the panel dark (alarms, link, uploads must not depend on the screen).
  {
    static bool wasOff = false;
    bool off = gPower.screenOff();
    // A raise does not restart the re-lock timer, or a moving arm would never re-lock. Only touch or a button does.
    if (gPower.motionWoke() && (gBtn->okActive() || gBtn->touchActive() || ux_port_screen()->touchDown())) gPower.clearMotionWake();
    if (off) gPower.clearMotionWake();
    if (off != wasOff && !(wasOff && gPower.motionWoke())) { wasOff = off; os_screen_event(!off); }
    os_service();                                           // loop task: CRC / JSON / flash / alarm poll / voice pump (never touches LVGL)
    static uint32_t lastUi = 0;
    if (millis() - lastUi >= 30) {                          // UI task work: events, unlock chain, banners, alarm overlay
      lastUi = millis();
      ux_port_lock(); os_ui_tick(); gOnFace = os_on_face(); ux_port_unlock_quiet(); // quiet: the render task picks changes up on its own timer
    }
  }
#endif

  // 1. DEFERRED MODE SWITCH — first, before anything can return early (original ordering).
  if (processModeSwitch()) return;
  if (gKeyWipePending && gMode == UxMode::BLE) wipeVaultKey();   // deferred from a lock during AP/Dashboard
  // ── deferred Bluetooth on/off (see gBlePending) ───────────────────────────
  if (gBlePending && gModeState == ModeSwitch::IDLE && gMode != UxMode::AP) {
    gBlePending = false;
    bool want = gBleWanted;
    // Off = stop advertising and drop links at once; OsRadio stops the stack if it stays off.
    // On = advertise again, restarting the stack with resume() if it is down.
    if (!osRadio.setBluetooth(want)) gBleWanted = osRadio.wanted();   // AP / Dashboard holds the radio
  }
  if (osRadio.takeFailure()) { ux_port_lock(); ux_toast("Could not start Bluetooth", UX_TOAST_ERROR); ux_port_unlock(); }

  // 2. Keep servicing the active connection mode regardless of screen state: Dashboard frames
  //    and the AP's DNS / idle timers must not stop because the panel went dark.
  if (gMode == UxMode::DASHBOARD) gSerial->tick();
  if (gMode == UxMode::AP) APModeManager::getInstance().tick();
  APModeManager::getInstance().reapRetired();
  // The info page is up exactly while its mode runs: it may have been swiped away, lost to a busy page
  // transition, or be left over after AP mode stopped itself.
  // Never with a finger down: an edge swipe holds a pointer to the page it is dragging.
  static uint32_t lastPageSync = 0;
  if (gModeState == ModeSwitch::IDLE && now - lastPageSync >= 250 && (gPower.screenOff() || !ux_port_screen()->touchDown())) {
    lastPageSync = now;
    ux_port_lock(); ux_modeinfo_sync(gUnlocked ? gMode : UxMode::BLE); ux_port_unlock();
  }
  // Before the screen-off early return below: the request comes from the PC, so the watch is usually dark.
  if (gBle->consumeUnlockHint()) {
    gPower.keepAwake();
    ux_port_lock(); ux_toast("Unlock the watch to paste", UX_TOAST_ERROR); ux_port_unlock();
    haptics.play(UxHaptic::Error);
  }

  if (now - lastBtn >= BTN_POLL_MS) { lastBtn = now; gBtn->poll(); }
  lowBatteryGuard(now);

  // ── interaction tracking ──────────────────────────────────────────────────
  // lv_display_get_inactive_time() was the auto-lock clock before, but it also
  // reset on animations the user never caused (marquee, toasts, TOTP arcs), so
  // the vault could stay unlocked for as long as the screen animated. We now
  // track REAL input only: touch, either button.
  // Dark: no touch read here. pollWake() below already reads it, at its own rate.
  bool touching = gBtn->touchActive() || (!gPower.screenOff() && ux_port_screen()->touchDown());
  // A press that begins in the dark only wakes (no click); the press that put the watch to sleep does not.
  if ((touching || gBtn->okActive()) && gPower.screenOff() && !gWakeBlock) {
    if (ux_port_screen()->touchDown()) ux_port_swallow_touch();   // only for a finger, or the NEXT tap gets eaten
    swallowBtn = true;
    ux_port_lock(); lv_display_trigger_activity(nullptr); ux_port_unlock();
  }
  if ((touching || gBtn->okActive()) && !(gWakeBlock && gPower.screenOff())) {
    gLastUserAction = now;
    gPower.noteActivity();
  }
  if (gBle->pairingActive()) gPower.keepAwake();

  // ── idle policy ───────────────────────────────────────────────────────────
  // On external power in Dashboard / AP mode, or on the watch face, idle only dims: no AOD / off.
  const bool hold = gPower.externalPower() && (gMode != UxMode::BLE || gOnFace);
  gPower.setHold(hold);
  if (gPower.takePlugIn() && hold) gPower.keepAwake();           // plugged in while dark: show the screen again
  gPower.setUsbProtocolActive(gMode == UxMode::DASHBOARD);
  gPower.update();
  {
    static uint32_t lastShift = 0;                               // AMOLED burn-in protection while held dim
    if (now - lastShift >= 250) {
      lastShift = now;
      ux_port_lock(); os_idle_shift(hold && gPower.state() == PowerManager::State::DIM, now); ux_port_unlock_quiet();
    }
  }
#if defined(OS_ENABLED) && OS_ENABLED
  // A screen held lit never "goes dark", so apply the device re-lock here, counted from the last real input.
  if (hold && gMode == UxMode::BLE && !gPower.screenOff() && osSecurity.unlocked() &&
      (uint32_t)(millis() - gLastUserAction) > gScreenTimeoutMs + (uint32_t)os_relock_ms()) {
    ux_port_lock(); os_lock_device(false); ux_port_unlock();
  }
#endif
  // The lock that PWR skipped to keep the Dashboard's USB session: apply it once that session has no reason to live.
  if (gPwrLockOwed && (!gPower.externalPower() || (gMode != UxMode::DASHBOARD && gModeState == ModeSwitch::IDLE))) {
    gPwrLockOwed = false;
#if defined(OS_ENABLED) && OS_ENABLED
    if (osSecurity.unlocked() || gUnlocked) { ux_port_lock(); os_lock_device(false); ux_port_unlock(); }
#else
    if (gUnlocked) { ux_port_lock(); ux_app_lock(); ux_port_unlock(); }
#endif
  }

  // ── auto-lock (deterministic: counts real interactions only) ─────────────
  uint32_t autoLockMs = gVault->getAutoLockMs();
  // Auto-lock applies ONLY in Bluetooth mode, as in the original (its `exempt` list contains
  // DASHBOARD and AP). Locking while AP/Dashboard run destroyed the info page and cleared the
  // session under a live web server / serial protocol: the mode kept running with no page,
  // and tapping its tile then did nothing ("same mode").
  if (gUnlocked && autoLockMs > 0 && gMode == UxMode::BLE && gModeState == ModeSwitch::IDLE &&
      (now - gLastUserAction) > autoLockMs) {
#if defined(OS_ENABLED) && OS_ENABLED
    ux_port_lock(); os_vault_lock_if_active(); ux_port_unlock();          // idle timeout closes the VAULT, not the whole watch
#else
    ux_port_lock(); ux_app_lock(); ux_port_unlock();
#endif
    gAudio->play(Tone::LOCK);
    haptics.play(UxHaptic::Lock);
    Serial.println("[UX] auto-lock fired");
  }

  // ── screen off / AOD: only watch for wake sources ─────────────────────────
  if (gWakeBlock) {
    if (anyWakeSourceHeld()) gWakeBlockClearSince = 0;
    else if (gWakeBlockClearSince == 0) gWakeBlockClearSince = now;
    else if ((uint32_t)(now - gWakeBlockClearSince) >= 250) gWakeBlock = false;
    if (gWakeBlock && gPower.screenOff()) return;            // still the old press: stay dark
  }
  if (gPower.screenOff()) {
    if (!gPower.pollWake()) return;
    if (ux_port_screen()->touchDown()) ux_port_swallow_touch();   // the waking touch must not press a key
    ux_port_lock(); lv_display_trigger_activity(nullptr); ux_port_unlock();
    swallowBtn = true;                                     // nor may the waking button press act
    gLastUserAction = millis();
  }
  static bool offLatch = false;                     // v6.3: one trigger per hold (standby returns while the finger may still be down)
  if (!gBtn->touchActive()) offLatch = false;
  if (!offLatch && gBtn->touchActive() && gBtn->touchHoldDuration() >= 5000) { offLatch = true; powerOffNow(); return; }

  if (swallowBtn) {
    // touchReleased() stays true until the next button poll (20 ms), longer than one tick: wait it out.
    if (!gBtn->okActive() && !gBtn->touchActive() && !gBtn->touchReleased() &&
        digitalRead(BOOT_PIN) == HIGH && digitalRead(PWR_PIN) == LOW) swallowBtn = false;   // raw pins: debounce lags the wake
    return;
  }

  // ── PWR key: short press = lock + screen off, hold 5 s = power off ───────
  if (gBtn->touchReleased() && gBtn->lastTouchDuration() < 800) {
    if (gPower.wakePressPending()) { gPower.sleepNow(); return; }   // release of the wake press: no lock, no sleep
    // Dashboard on USB: locking closes the Vault app, which ends Dashboard mode and drops the PC. Screen off only.
    if (gMode == UxMode::DASHBOARD && gPower.externalPower()) {
#if defined(OS_ENABLED) && OS_ENABLED
      ux_port_lock(); os_alerts_dismiss(); ux_port_unlock();
#endif
      gPwrLockOwed = true;
      armWakeBlock();
      gPower.sleepNow();
      return;
    }
#if defined(OS_ENABLED) && OS_ENABLED
    ux_port_lock(); os_alerts_dismiss(); ux_port_unlock();    // or a locked watch would keep ringing
    if (osSecurity.unlocked() || gUnlocked) {                 // PWR = lock the whole watch (apps stopped, vault closed) + screen off
      ux_port_lock(); os_lock_device(false); ux_port_unlock();
      gAudio->play(Tone::LOCK);
      haptics.play(UxHaptic::Lock);
    }
#else
    if (gUnlocked) {
      ux_port_lock(); ux_app_lock(); ux_port_unlock();
      gAudio->play(Tone::LOCK);
      haptics.play(UxHaptic::Lock);
    }
#endif
    armWakeBlock();
    gPower.sleepNow();
    return;
  }
#if defined(OS_ENABLED) && OS_ENABLED
  static uint32_t lastOk = 0;                       // BOOT double-press = unlock gesture; the PIN still follows
  if (gBtn->okPressed()) {
    if (lastOk && now - lastOk <= 600) {
      lastOk = 0;
      ux_port_lock(); if (!osSecurity.unlocked() && os_on_face()) os_begin_unlock(); ux_port_unlock();
    } else lastOk = now;
  }
#endif
  // ── Bluetooth pairing prompt ──────────────────────────────────────────────
  if (gBle->pairingActive() && !pairShown) {
    pairShown = true;
    gPower.noteActivity();                                  // the user has to see it to tap Pair
    ux_port_lock(); lv_display_trigger_activity(nullptr);
    ux_pair_show(gBle->pairingPasskey(), onPairCancel, gBle->pairingNeedsConfirm() ? onPairConfirm : nullptr);
    keepOverlay(); ux_port_unlock();
  }
  if (gBle->consumePairingDone()) {
    ux_port_lock();
    if (pairShown) { ux_pair_hide(); pairShown = false; }
    const bool paired = gBle->pairingSucceeded();
    ux_toast(paired ? "Bluetooth paired" : "Pairing failed", paired ? UX_TOAST_OK : UX_TOAST_ERROR);
    ux_port_unlock();
    haptics.play(paired ? UxHaptic::Ok : UxHaptic::Error);
  }

  // v6.2: one-shot, a few seconds after boot: compare the battery with what it was when
  // we last powered off, so a leak while \"off\" is visible (About -> Last power-off).
  static bool offChecked = false;
  if (!offChecked && millis() > 5000) {
    offChecked = true;
    int offPct = settingsMgr.getInt("off_pct", -1);
    if (offPct >= 0) {
      int how = settingsMgr.getInt("off_how", 0);
      int nowPct = gPmu->getBatteryPercent();
      snprintf(gOffReport, sizeof(gOffReport), "%s %d%% > %d%%", how ? "Sleep" : "PMU", offPct, nowPct);
      Serial.printf("[UX] last power-off: %s (mv at off=%d)\n", gOffReport, (int)settingsMgr.getInt("off_mv", 0));
      settingsMgr.setInt("off_pct", -1);
    }
  }
  if (gBrightDirty && (int32_t)(millis() - gBrightSaveAt) >= 0) {
    gBrightDirty = false;
    settingsMgr.setInt("ux_bright", gBrightness);
  }

  drainTypeJobs();
}

// Accessor for the mode-info page (dashboard pairing code display).
SerialProtocol* uxRuntimeSerial() { return gSerial; }

uint32_t uxRuntimeLoopDelayMs() {
  // While the panel is dark we can afford a slower loop; the LVGL task keeps
  // its own 60 Hz rhythm when the screen is lit.
  if (!gPower.screenOff()) return LOOP_DELAY_ACTIVE_MS;
#if defined(OS_ENABLED) && OS_ENABLED
  if (!os_flip_wake_enabled()) return 2 * LOOP_DELAY_OFF_MS;   // no motion sampling: half as many wake-ups
#endif
  return LOOP_DELAY_OFF_MS;
}

#if defined(UX_TEST_HOOKS) && UX_TEST_HOOKS
void uxRuntimeTestKeepAwake() {
  gLastUserAction = millis();   // auto-lock clock
  gPower.noteActivity();        // screen-off / dim clock (PowerManager)
}

void uxRuntimeTestPowerStatus() {
  const char* st = gPower.state() == PowerManager::State::ACTIVE ? "ACTIVE" :
                   (gPower.state() == PowerManager::State::DIM ? "DIM" : "OFF");
  Serial.printf("[TEST_POWER] uptime_ms=%lu vbat_mv=%u gauge_pct=%u batt_pct=%u "
                "charging=%d usb=%d pwr=%s cpu_mhz=%u loop_delay_ms=%u "
                "aod=%d ble_want=%d ble_conn=%d fps=%d bright=%d "
                "screen_timeout_ms=%lu heap=%lu\n",
                (unsigned long)millis(),
                gPmu ? (unsigned)gPmu->getBatteryMv() : 0u,
                gPmu ? (unsigned)gPmu->getGaugePercent() : 0u,
                gPmu ? (unsigned)gPmu->getBatteryPercent() : 0u,
                gPmu && gPmu->isCharging() ? 1 : 0,
                gPmu && gPmu->vbusPresent() ? 1 : 0,
                st,
                (unsigned)gPower.cpuMHz(),
                (unsigned)gPower.loopDelayMs(),
                os_power_state() == OsPowerState::Aod ? 1 : 0,
                gBleWanted ? 1 : 0,
                gBle && gBle->isConnected() ? 1 : 0,
                ux_port_fps(),
                gBrightness,
                (unsigned long)gScreenTimeoutMs,
                (unsigned long)ESP.getFreeHeap());
}
#else
void uxRuntimeTestKeepAwake() {}
void uxRuntimeTestPowerStatus() {}
#endif
