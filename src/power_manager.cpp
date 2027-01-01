#include "power_manager.h"
#include "board_config.h"
#include "screen_ctl.h"
#include "pmu_manager.h"
#include "settings_manager.h"
#include <driver/gpio.h>
#include <driver/usb_serial_jtag.h>
#include <esp_pm.h>
#include <esp_timer.h>
#include <NimBLEDevice.h>
#include <sys/stat.h>
#include <stdio.h>
#include <unistd.h>

#if UX_NEW_UI
#include "ux_port.h"
#endif
// Agent 3's modules switch themselves on once their headers are merged.
#if UX_NEW_UI && defined(OS_ENABLED) && OS_ENABLED && __has_include("os/os_aod.h")
#define OS_HAVE_AOD 1
#include "os/os_aod.h"
#endif
#if defined(OS_ENABLED) && OS_ENABLED
#include "os/os_storage.h"
#endif
#if __has_include("os/os_motion.h")
#define OS_HAVE_MOTION 1
#include "os/os_motion.h"
#endif

static const char* PWR_LOG      = "/littlefs/pwr_log.csv";   // LittleFS mount point (main.cpp)
static const char* PWR_LOG_OLD  = "/littlefs/pwr_log.old";
static const long  PWR_LOG_MAX  = 16 * 1024;           // per file, about 7 h at one line a minute

#if CONFIG_PM_ENABLE
static esp_pm_lock_handle_t s_noSleep = nullptr;
#endif
#if CONFIG_PM_LIGHT_SLEEP_CALLBACKS
static volatile uint32_t s_sleptMs = 0;                // total light-sleep time since boot
static esp_err_t IRAM_ATTR onSleepExit(int64_t us, void*) {
  static uint32_t rem = 0;
  uint32_t t = rem + (uint32_t)us;
  s_sleptMs = s_sleptMs + t / 1000;
  rem = t % 1000;
  return ESP_OK;
}
#endif

void PowerManager::begin(IScreenCtl* disp, PmuManager* pmu) {
  _disp = disp;
  _pmu = pmu;
  os_power_init(millis(), [](OsPowerState f, OsPowerState t, void* c) {
    static_cast<PowerManager*>(c)->onChange(f, t);
  }, this);
  syncAodPref();

#if CONFIG_PM_ENABLE
  // Keep pins in their running state during light sleep (the IDF default floats them).
  static const uint8_t PINS[] = { BOOT_PIN, PWR_PIN, TP_INT, TP_RESET, IMU_INT1, PA_CTRL, HAPTIC_PIN,
                                  LCD_CS, LCD_RESET, LCD_SCLK, LCD_SDIO0, LCD_SDIO1, LCD_SDIO2, LCD_SDIO3,
                                  I2C_SDA, I2C_SCL, SD_CS, SD_SCK, SD_MOSI, SD_MISO };
  for (uint8_t p : PINS) gpio_sleep_sel_dis((gpio_num_t)p);

  if (esp_pm_lock_create(ESP_PM_NO_LIGHT_SLEEP, 0, "screen/usb", &s_noSleep) == ESP_OK) {
    esp_pm_lock_acquire(s_noSleep);
    _awakeLocked = true;
    esp_pm_config_t cfg = {};
    cfg.max_freq_mhz = CPU_MHZ_ACTIVE;
    cfg.min_freq_mhz = CPU_MHZ_IDLE;
    cfg.light_sleep_enable = true;
    esp_err_t e = esp_pm_configure(&cfg);
    Serial.printf("[PWR] esp_pm %d/%d MHz + light sleep: %s\n", CPU_MHZ_ACTIVE, CPU_MHZ_IDLE, esp_err_to_name(e));
  }
#if CONFIG_PM_LIGHT_SLEEP_CALLBACKS
  esp_pm_sleep_cbs_register_config_t cbs = {};
  cbs.exit_cb = onSleepExit;
  esp_pm_light_sleep_register_cbs(&cbs);
#endif
#else
  Serial.println("[PWR] CONFIG_PM_ENABLE is off: no light sleep");
#endif
#if defined(OS_HAVE_MOTION)
  Serial.printf("[PWR] motion wake: %s\n", os_motion_begin() ? "on" : "unavailable");
#endif
  FILE* f = fopen(PWR_LOG, "a");
  if (f) { fputs("boot\n", f); fclose(f); }
}

// Settings stores "ux_aod"; pick up a change just before the screen goes dark.
void PowerManager::syncAodPref() {
  int8_t pref = 0;
#if UX_NEW_UI
  pref = settingsMgr.getBool("ux_aod", false) ? 1 : 0;
#endif
  // Battery saver: no always-on display at 20 % or less, unless on external power.
  if (pref && !_extPower && _pmu && _pmu->isOK() && _pmu->batteryPresent() && _pmu->getBatteryPercent() <= 20) pref = 0;
  if (pref != _aodPref) { _aodPref = pref; os_power_set_aod_enabled(pref); }
}

void PowerManager::applySleepLock() {
#if CONFIG_PM_ENABLE
  if (!s_noSleep) return;
  bool want = !os_power_dark() || _onUsb;
  if (want == _awakeLocked) return;
  _awakeLocked = want;
  if (want) esp_pm_lock_acquire(s_noSleep); else esp_pm_lock_release(s_noSleep);
#endif
}

void PowerManager::onChange(OsPowerState from, OsPowerState to) {
  const bool wasDark = from == OsPowerState::Aod || from == OsPowerState::Off;
  switch (to) {
    case OsPowerState::Active:
      _standby = false;
      applySleepLock();                              // stay awake before touching the panel
      if (!_disp) break;
      if (wasDark) {
        _wakes++;
        _disp->wakePanel();
        Serial.println("[PWR] screen ON");
#if defined(OS_HAVE_AOD)
        if (from == OsPowerState::Aod) {             // os_aod fades the dial out and the brightness up
          ux_port_lock(); os_aod_exit_animated(); ux_port_unlock();
          break;
        }
#endif
      }
      _disp->setBrightness(activeBrightness());
      break;
    case OsPowerState::Dim: {
      syncAodPref();
      uint8_t user = activeBrightness();
      if (_disp) _disp->setBrightness(user < BRIGHTNESS_DIM ? user : BRIGHTNESS_DIM);
      break;
    }
    case OsPowerState::Aod:
#if defined(OS_HAVE_AOD)
      if (from == OsPowerState::Off && _disp) _disp->setBrightness(os_aod_brightness());
      {
        const uint8_t user = activeBrightness();     // the fade starts at what the panel shows now
        _aodStart = from == OsPowerState::Active ? user : from == OsPowerState::Dim ? (user < BRIGHTNESS_DIM ? user : BRIGHTNESS_DIM) : os_aod_brightness();
      }
      ux_port_lock(); os_aod_enter(); ux_port_unlock();   // fades from the current brightness
      ux_port_aod_set(true);
      Serial.println("[PWR] screen AOD");
      applySleepLock();
      break;
#endif
      // fallthrough (old UI has no AOD)
    case OsPowerState::Off:
      if (_disp) _disp->sleepPanel();
      Serial.println("[PWR] screen OFF");
      applySleepLock();
      break;
  }
}

void PowerManager::noteActivity() {
  uint8_t reason = 3;
  if (os_power_dark() && digitalRead(PWR_PIN) == HIGH) reason = 1;   // arms the release guard
  os_power_wake(reason);
  os_power_update(millis());
}

void PowerManager::sleepNow() {
  syncAodPref();
  os_power_sleep_now(millis());
}

bool PowerManager::pollWake() {
  if (!os_power_dark()) return false;
  const bool button = digitalRead(BOOT_PIN) == LOW || digitalRead(PWR_PIN) == HIGH;
  bool touch = false;
  if (!button) {
    uint32_t now = millis();
    if (now - _lastWakePoll < WAKE_POLL_MS) return false;
    _lastWakePoll = now;
    touch = _disp && _disp->touchDown();
  }
  if (!button && !touch) return false;
  noteActivity();
  return true;
}

#if defined(OS_HAVE_MOTION)
static bool flipWakeOn() {                           // the Settings switch (OS builds only)
#if defined(OS_ENABLED) && OS_ENABLED
  return os_flip_wake_enabled();
#else
  return true;
#endif
}
#endif

void PowerManager::update() {
  uint32_t now = millis();

  if (now - _lastUsbCheck > 1000) {
    _lastUsbCheck = now;
    // USB light sleep would drop the serial port: stay awake with VBUS or a host.
    const bool ext = usb_serial_jtag_is_connected() || (_pmu && _pmu->isOK() && _pmu->vbusPresent());
    _onUsb = ext || now < 8000;
    if (_extKnown && ext && !_extPower) _pluggedIn = true;
    _extPower = ext;
    _extKnown = true;
  }
  if (!os_power_dark()) _litMs += now - _lastTick;
  _lastTick = now;

#if defined(OS_HAVE_MOTION)
  // Sampled only while dim or dark. A raise is not the user authenticating: see motionWoke().
  if (os_power_state() != OsPowerState::Active && !_standby && flipWakeOn() && os_motion_take_raise_event()) {
    if (os_power_dark()) { _motionWoke = true; _raises++; }
    os_power_wake(2);
  }
#endif
  os_power_update(now);
  applySleepLock();

  if (now - _lastLog >= 60000) { _lastLog = now; minuteLog(); }

  // Print the stored battery log each time a computer opens the port.
  const bool host = _onUsb && !_usbBusy && (bool)Serial;
  if (!host) { _hostSeen = false; _hostSince = 0; }
  else if (!_hostSeen) {
    if (!_hostSince) _hostSince = now;
    else if (now - _hostSince > 3000) { _hostSeen = true; dumpLog(); }
  }
}

// One line per minute: serial always, flash only on battery (serial needs USB, which charges).
void PowerManager::minuteLog() {
  if (!_pmu || !_pmu->isOK()) return;
  const uint8_t pct = _pmu->getBatteryPercent();     // also keeps the estimator running while dark
  const uint16_t mv = _pmu->getBatteryMv();
  const bool usb = _pmu->vbusPresent();
  const int ble = NimBLEDevice::isInitialized() && NimBLEDevice::getServer()
                      ? (int)NimBLEDevice::getServer()->getConnectedCount() : 0;
  static const char* NAMES[] = { "active", "dim", "aod", "off" };
  unsigned sleptPct = 0;
#if CONFIG_PM_LIGHT_SLEEP_CALLBACKS
  static uint32_t lastSlept = 0;
  const uint32_t slept = s_sleptMs;
  sleptPct = (unsigned)((slept - lastSlept) / 600);   // % of the last 60 s
  lastSlept = slept;
#endif
  char line[80];
  snprintf(line, sizeof(line), "%lu,%s,%u,%u,%d,%d,%u,%u,%u,%u\n", (unsigned long)(millis() / 1000),
           NAMES[(int)os_power_state()], (unsigned)mv, (unsigned)pct, usb ? 1 : 0, ble, sleptPct,
           (unsigned)(_litMs / 1000), (unsigned)_wakes, (unsigned)_raises);
  _litMs = 0; _wakes = 0; _raises = 0;
  if (!_usbBusy) {
    Serial.printf("[PWR] sec,state,mv,pct,usb,ble,sleep%%,lit_s,wakes,raise_wakes = %s", line);
    _pmu->logStatus();
  }
  if (usb) return;

  struct stat st;
  if (stat(PWR_LOG, &st) == 0 && st.st_size > PWR_LOG_MAX) {
    unlink(PWR_LOG_OLD);
    rename(PWR_LOG, PWR_LOG_OLD);
  }
  FILE* f = fopen(PWR_LOG, "a");
  if (f) { fputs(line, f); fclose(f); }
}

void PowerManager::dumpLog() {
  Serial.println("[PWR] ---- battery log: sec,state,mv,pct,usb,ble,sleep%,lit_s,wakes,raise_wakes ----");
  for (const char* path : { PWR_LOG_OLD, PWR_LOG }) {
    FILE* f = fopen(path, "r");
    if (!f) continue;
    char line[80];
    while (fgets(line, sizeof(line), f)) Serial.print(line);
    fclose(f);
  }
  Serial.println("[PWR] ---- end of battery log ----");
#if CONFIG_PM_ENABLE
  esp_pm_dump_locks(stdout);                           // shows anything that blocks light sleep
#endif
}
