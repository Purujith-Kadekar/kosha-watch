#include "ble_keyboard_manager.h"
#include "os/os_config.h"
#include <esp_random.h>
#include <esp_heap_caps.h>
#include <string.h>
#include <ctype.h>
#include <ArduinoJson.h>
#include "passkey_manager.h"
#include "os/os_config.h"

// BLE transmit power in dBm (supported steps: -12 -9 -6 -3 0 3 6 9).
#ifndef BLE_MIN_FREE_INTERNAL
#define BLE_MIN_FREE_INTERNAL 30000   // bytes of internal RAM required to (re)start the BLE controller
#endif

#ifndef BLE_TX_POWER_DBM
#define BLE_TX_POWER_DBM 0
#endif

#define KEYBOARD_REPORT_ID 1
#define MOD_LEFT_SHIFT      0x02

// Domain-sync GATT service — separate from the HID service. The extension's
// Python bridge writes a hostname to SYNC_DOMAIN_UUID; the device looks it
// up in the (already-unlocked) in-memory vault and, on a match, types the
// password via the HID service and notifies SYNC_STATUS_UUID with "FOUND".
// No password ever crosses this characteristic — only FOUND/NOT_FOUND.
// These UUIDs must match SERVICE_UUID/DOMAIN_CHAR_UUID/STATUS_CHAR_UUID in
// bridge/ble_bridge.py exactly.
static const char* SYNC_SERVICE_UUID = "4fafc201-1fb5-459e-8fcc-c5c9c331914b";
static const char* SYNC_DOMAIN_UUID  = "beb5483e-36e1-4688-b7f5-ea07361b26a8";
static const char* SYNC_STATUS_UUID  = "0ce50f6e-0b58-4f4c-a092-8b1c6f6b0e1a";
// Passkey (WebAuthn) create/sign channel -- same service as domain-sync
// above, two more characteristics. The bridge writes a small JSON command
// to PASSKEY_REQUEST_UUID and gets the result via a NOTIFY on
// PASSKEY_RESPONSE_UUID. Unlike domain-sync (which only ever returns
// FOUND/NOT_FOUND), this channel carries real data: public keys and
// signatures -- but NEVER the private key, which never leaves
// VaultManager (see generateAndAddPasskey()/signWithPasskey()).
static const char* PASSKEY_REQUEST_UUID  = "a1e30f4c-2d3b-4f8a-9c1e-6b7d8e9f0a1b";
static const char* PASSKEY_RESPONSE_UUID = "b2f41a5d-3e4c-4a9b-8d2f-7c8e9f0a1b2c";

// Standard USB HID keyboard report descriptor: report ID 1, one modifier
// byte + one reserved byte + six keycode bytes (8-byte input report).
// This is the well-known boilerplate descriptor used by essentially every
// USB/BLE HID keyboard implementation.
static const uint8_t HID_REPORT_DESCRIPTOR[] = {
  0x05, 0x01,                    // USAGE_PAGE (Generic Desktop)
  0x09, 0x06,                    // USAGE (Keyboard)
  0xA1, 0x01,                    // COLLECTION (Application)
  0x85, KEYBOARD_REPORT_ID,      //   REPORT_ID (1)
  0x05, 0x07,                    //   USAGE_PAGE (Keyboard)
  0x19, 0xE0,                    //   USAGE_MINIMUM (Left Control)
  0x29, 0xE7,                    //   USAGE_MAXIMUM (Right GUI)
  0x15, 0x00,                    //   LOGICAL_MINIMUM (0)
  0x25, 0x01,                    //   LOGICAL_MAXIMUM (1)
  0x75, 0x01,                    //   REPORT_SIZE (1)
  0x95, 0x08,                    //   REPORT_COUNT (8)
  0x81, 0x02,                    // INPUT (Data,Var,Abs) — modifier byte
  0x95, 0x01,                    //   REPORT_COUNT (1)
  0x75, 0x08,                    //   REPORT_SIZE (8)
  0x81, 0x03,                    // INPUT (Cnst,Var,Abs) — reserved byte
  0x95, 0x06,                    //   REPORT_COUNT (6)
  0x75, 0x08,                    //   REPORT_SIZE (8)
  0x15, 0x00,                    //   LOGICAL_MINIMUM (0)
  0x25, 0x65,                    //   LOGICAL_MAXIMUM (101)
  0x05, 0x07,                    //   USAGE_PAGE (Keyboard)
  0x19, 0x00,                    //   USAGE_MINIMUM (Reserved)
  0x29, 0x65,                    //   USAGE_MAXIMUM (Keyboard Application)
  0x81, 0x00,                    // INPUT (Data,Ary,Abs) — 6 keycodes
  0xC0                            // END_COLLECTION
};

// Standard US-QWERTY printable ASCII -> USB HID usage code. Written out
// explicitly (rather than trusting an opaque lookup table) so every entry
// is individually checkable against the USB HID usage tables.
static bool asciiToHid(char c, uint8_t& keycode, uint8_t& modifier) {
  modifier = 0;
  if (c >= 'a' && c <= 'z') { keycode = 0x04 + (c - 'a'); return true; }
  if (c >= 'A' && c <= 'Z') { keycode = 0x04 + (c - 'A'); modifier = MOD_LEFT_SHIFT; return true; }
  if (c >= '1' && c <= '9') { keycode = 0x1E + (c - '1'); return true; }
  switch (c) {
    case '0':  keycode = 0x27; return true;
    case ' ':  keycode = 0x2C; return true;
    case '-':  keycode = 0x2D; return true;
    case '_':  keycode = 0x2D; modifier = MOD_LEFT_SHIFT; return true;
    case '=':  keycode = 0x2E; return true;
    case '+':  keycode = 0x2E; modifier = MOD_LEFT_SHIFT; return true;
    case '[':  keycode = 0x2F; return true;
    case '{':  keycode = 0x2F; modifier = MOD_LEFT_SHIFT; return true;
    case ']':  keycode = 0x30; return true;
    case '}':  keycode = 0x30; modifier = MOD_LEFT_SHIFT; return true;
    case '\\': keycode = 0x31; return true;
    case '|':  keycode = 0x31; modifier = MOD_LEFT_SHIFT; return true;
    case ';':  keycode = 0x33; return true;
    case ':':  keycode = 0x33; modifier = MOD_LEFT_SHIFT; return true;
    case '\'': keycode = 0x34; return true;
    case '"':  keycode = 0x34; modifier = MOD_LEFT_SHIFT; return true;
    case '`':  keycode = 0x35; return true;
    case '~':  keycode = 0x35; modifier = MOD_LEFT_SHIFT; return true;
    case ',':  keycode = 0x36; return true;
    case '<':  keycode = 0x36; modifier = MOD_LEFT_SHIFT; return true;
    case '.':  keycode = 0x37; return true;
    case '>':  keycode = 0x37; modifier = MOD_LEFT_SHIFT; return true;
    case '/':  keycode = 0x38; return true;
    case '?':  keycode = 0x38; modifier = MOD_LEFT_SHIFT; return true;
    case '!':  keycode = 0x1E; modifier = MOD_LEFT_SHIFT; return true;
    case '@':  keycode = 0x1F; modifier = MOD_LEFT_SHIFT; return true;
    case '#':  keycode = 0x20; modifier = MOD_LEFT_SHIFT; return true;
    case '$':  keycode = 0x21; modifier = MOD_LEFT_SHIFT; return true;
    case '%':  keycode = 0x22; modifier = MOD_LEFT_SHIFT; return true;
    case '^':  keycode = 0x23; modifier = MOD_LEFT_SHIFT; return true;
    case '&':  keycode = 0x24; modifier = MOD_LEFT_SHIFT; return true;
    case '*':  keycode = 0x25; modifier = MOD_LEFT_SHIFT; return true;
    case '(':  keycode = 0x26; modifier = MOD_LEFT_SHIFT; return true;
    case ')':  keycode = 0x27; modifier = MOD_LEFT_SHIFT; return true;
    default: return false;
  }
}

// ═══════════════════════════════════════════════════════════════════════════════
//  BLE INIT — order matches the working Proper code.txt:
//    1. init()
//    2. setPower()
//    3. createServer() + setCallbacks()
//    4. setSecurityAuth() + setSecurityIOCap()   ← AFTER server creation
//    5. HID device setup + advertising
//
//  The previous order had security config BEFORE createServer(), which
//  prevented BLE from starting on some ESP32-S3 dual-framework builds.
// ═══════════════════════════════════════════════════════════════════════════════
#if defined(OS_ENABLED) && OS_ENABLED
// WatchOS hooks (strong versions live in services/ventuno_ble.cpp). Weak no-ops keep non-OS builds linking.
void ventuno_ble_attach(NimBLEServer*) __attribute__((weak));
void ventuno_ble_on_board(uint16_t conn) __attribute__((weak));   // the board link changed (BLE_NO_CONN = gone)
void ventuno_ble_on_discoverable(bool) __attribute__((weak));
void ventuno_ble_on_stack_down() __attribute__((weak));
#define VL_HOOK(call) do { call; } while (0)
#define VL_HAVE(fn) (fn != nullptr)
#else
#define VL_HOOK(call) do {} while (0)
#define VL_HAVE(fn) false
#endif

// ── Connection table ─────────────────────────────────────────────────────────
// Written by NimBLE callbacks, read by the loop task. The hooks run OUTSIDE the lock.
static BlePeers s_peers;
static portMUX_TYPE s_peersMux = portMUX_INITIALIZER_UNLOCKED;
static uint16_t s_boardUp = BLE_NO_CONN;          // last value reported to the companion service

template <class F> static void peersChange(F f) {
  portENTER_CRITICAL(&s_peersMux);
  f(s_peers);
  uint16_t b = s_peers.board();
#if defined(OS_ENABLED) && OS_ENABLED
  if (OS_CFG_LINK_REQUIRE_ENC && !s_peers.encrypted(b)) b = BLE_NO_CONN;
#endif
  const bool changed = (b != s_boardUp);
  s_boardUp = b;
  portEXIT_CRITICAL(&s_peersMux);
  if (changed && VL_HAVE(ventuno_ble_on_board)) VL_HOOK(ventuno_ble_on_board(b));
}

void bleLinkSubscribe(uint16_t c, uint8_t bit, bool on) { peersChange([&](BlePeers& p) { p.setSub(c, bit, on); }); }
void bleLinkBoardWrite(uint16_t c) { peersChange([&](BlePeers& p) { p.claimBoard(c); }); }
void bleLinkBoardRead(uint16_t c)  { peersChange([&](BlePeers& p) { p.offerBoard(c); }); }
bool bleLinkSubscribed(uint16_t c, uint8_t bit) {
  portENTER_CRITICAL(&s_peersMux);
  const bool r = s_peers.subscribed(c, bit);
  portEXIT_CRITICAL(&s_peersMux);
  return r;
}

bool BleKeyboardManager::begin(const char* deviceName) {
  osRadio.bind(this);
  // v5.4: cache the name for resume(). Before the RAM check, so a refused boot can still be retried.
  if (deviceName && deviceName != _deviceName) {
    strncpy(_deviceName, deviceName, sizeof(_deviceName) - 1);
    _deviceName[sizeof(_deviceName) - 1] = '\0';
  }
  // v6.3: never start the controller without room for it. With ~0 free internal RAM
  // the BT controller asserts and panics (interrupt WDT) instead of failing cleanly.
  if (heap_caps_get_free_size(MALLOC_CAP_INTERNAL) < BLE_MIN_FREE_INTERNAL) {
    Serial.printf("[BLE] begin() refused: only %u bytes of internal RAM free (need %u)\n",
                  (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL), (unsigned)BLE_MIN_FREE_INTERNAL);
    return false;
  }
  if (!NimBLEDevice::init(deviceName)) {
    Serial.println("[BLE] begin(): NimBLEDevice::init failed");
    return false;
  }
  peersChange([](BlePeers& p) { p.clear(); });
  // 0 dBm is plenty for a keyboard a few metres away. The previous setting
  // (about +7 dBm) made every radio event several times more expensive.
  NimBLEDevice::setPower(BLE_TX_POWER_DBM);

  // Create the server and register callbacks BEFORE configuring security.
  // This matches the confirmed-working order in Proper code.txt's initBle().
  _server = NimBLEDevice::createServer();
  // v6.3.1 CRASH FIX: the 2nd argument is "deleteCallbacks" and DEFAULTS TO TRUE, i.e. when the
  // server is deleted (NimBLEDevice::deinit(true)) the library does `delete m_pServerCallbacks`.
  // `this` is the global BleKeyboardManager (never heap-allocated), so that delete corrupted
  // the heap and rebooted the watch on EVERY end() -> power off / AP mode / Dashboard all restarted.
  // We own this object: tell NimBLE never to delete it.
  _server->setCallbacks(this, false);

  // Security settings AFTER server creation — this is the fix.
  // DISPLAY_YESNO switches from Passkey Entry to Numeric Comparison: the
  // Security Manager (not our app) picks the 6-digit code, shows it on
  // both sides, and the user just confirms they match. See
  // onConfirmPassKey() below — onPassKeyDisplay() is kept only as a
  // fallback for older devices that don't support Numeric Comparison.
  NimBLEDevice::setSecurityAuth(true, OS_CFG_LINK_REQUIRE_MITM, true);          // bond, MITM, Secure Connections
  NimBLEDevice::setSecurityIOCap(OS_CFG_LINK_REQUIRE_MITM ? BLE_HS_IO_DISPLAY_YESNO : BLE_HS_IO_NO_INPUT_OUTPUT);

  _hid = new NimBLEHIDDevice(_server);
  _input = _hid->getInputReport(KEYBOARD_REPORT_ID);
  _input->setCallbacks(&_inputCallbacks);
  _hid->setManufacturer("Purujith Kadekar");
  _hid->setPnp(0x02, 0x05AC, 0x820A, 0x0110);
  _hid->setHidInfo(0x00, 0x01);
  _hid->setReportMap((uint8_t*)HID_REPORT_DESCRIPTOR, sizeof(HID_REPORT_DESCRIPTOR));
  // NimBLEHIDDevice::startServices() removed — deprecated in NimBLE-Arduino 2.1.
  // Services now auto-start when the server starts. Calling it generates
  // compiler warnings and is a no-op.

  NimBLEAdvertising* adv = NimBLEDevice::getAdvertising();
  adv->setAppearance(0x03C1); // BLE SIG appearance value: HID Keyboard
  adv->addServiceUUID(_hid->getHidService()->getUUID());
  // NimBLE-Arduino 2.x stopped putting the device name in the adv packet
  // automatically — without these two calls, Android/Windows/iPad all fall
  // back to showing the raw MAC address instead of "SecureVault".
  adv->setName(deviceName);
  adv->enableScanResponse(true);

  // Domain-sync service — created on the same GATT server as HID, but its
  // UUID is deliberately left out of the advertising payload (the legacy
  // 31-byte adv packet is already close to full with the HID service UUID
  // + appearance + name). The Python bridge finds it via service discovery
  // right after connecting, so it doesn't need to be advertised.
  NimBLEService* syncSvc = _server->createService(SYNC_SERVICE_UUID);
  _syncDomainChar = syncSvc->createCharacteristic(SYNC_DOMAIN_UUID, NIMBLE_PROPERTY::WRITE | NIMBLE_PROPERTY::WRITE_ENC);
  _syncStatusChar = syncSvc->createCharacteristic(SYNC_STATUS_UUID, NIMBLE_PROPERTY::NOTIFY);
  _syncDomainChar->setCallbacks(&_syncCallbacks);
  // Passkey create/sign channel -- two more characteristics on the SAME
  // sync service (same discovery path the bridge already uses).
  _passkeyRequestChar  = syncSvc->createCharacteristic(PASSKEY_REQUEST_UUID, NIMBLE_PROPERTY::WRITE | NIMBLE_PROPERTY::WRITE_ENC);
  _passkeyResponseChar = syncSvc->createCharacteristic(PASSKEY_RESPONSE_UUID, NIMBLE_PROPERTY::NOTIFY);
  _passkeyRequestChar->setCallbacks(&_passkeyCallbacks);
  if (VL_HAVE(ventuno_ble_attach)) VL_HOOK(ventuno_ble_attach(_server));   // WatchOS: companion service on this same server
  // NimBLEService::start() removed — deprecated in NimBLE-Arduino 2.x.
  // Services are started when the server starts. Calling it is a no-op
  // and generates deprecation warnings.

  _startAdvertising(true);   // fast burst first, then slow (see _tuneAdvertising)

  _stackUp = (_input != nullptr);
  return _stackUp;
}

uint16_t BleKeyboardManager::keyboardConn() const {
  if (!_stackUp) return BLE_NO_CONN;
  portENTER_CRITICAL(&s_peersMux);
  const uint16_t h = s_peers.keyboard();
  portEXIT_CRITICAL(&s_peersMux);
  return h;
}
bool BleKeyboardManager::keyboardReady() const { return keyboardConn() != BLE_NO_CONN; }
void BleKeyboardManager::logLinks() const {
  Serial.printf("[BLE] stack %s, %u link(s), keyboard host %u (65535 = none: needs an encrypted link subscribed to HID)\n",
                _stackUp ? "up" : "down", (unsigned)(_stackUp && _server ? _server->getConnectedCount() : 0), (unsigned)keyboardConn());
}

// Always to ONE link. notify() without a handle goes to every connected central, subscribed or not,
// encrypted or not - that would hand the password to the board or to a stranger.
static bool notifyRetry(NimBLECharacteristic* c, const uint8_t* d, size_t n, uint16_t conn, int tries) {
  for (int i = 0; i < tries; i++) {
    if (c->notify(d, n, conn)) return true;
    delay(8);                                   // out of mbufs: let the radio drain
  }
  return false;
}

bool BleKeyboardManager::sendReport(uint16_t conn, uint8_t modifier, uint8_t keycode) {
  if (conn == BLE_NO_CONN || conn != keyboardConn() || !_input) return false;
  uint8_t rpt[8] = { modifier, 0x00, keycode, 0x00, 0x00, 0x00, 0x00, 0x00 };
  if (!notifyRetry(_input, rpt, sizeof(rpt), conn, 5)) return false;
  delay(8);
  memset(rpt, 0, sizeof(rpt)); // key-up
  const bool up = notifyRetry(_input, rpt, sizeof(rpt), conn, 25);   // a lost key-up leaves the key stuck on the host
  delay(8);
  return up;
}

void BleKeyboardManager::typeTo(uint16_t conn, const char* s) {
  if (!s) return;
  for (size_t i = 0; s[i] != '\0'; i++) {
    uint8_t keycode, modifier;
    if (asciiToHid(s[i], keycode, modifier) && !sendReport(conn, modifier, keycode)) {
      Serial.println("[BLE] typing aborted: the keyboard link failed");
      return;
    }
  }
}

void BleKeyboardManager::typeString(const char* s) { typeTo(keyboardConn(), s); }
void BleKeyboardManager::sendEnter() { sendReport(keyboardConn(), 0x00, 0x28); }  // Keyboard Return (Enter)
void BleKeyboardManager::sendTab()   { sendReport(keyboardConn(), 0x00, 0x2B); }  // Keyboard Tab

void BleKeyboardManager::InputCallbacks::onSubscribe(NimBLECharacteristic*, NimBLEConnInfo& ci, uint16_t v) {
  bleLinkSubscribe(ci.getConnHandle(), BLE_SUB_HID, v & 1);
}

void BleKeyboardManager::onConnect(NimBLEServer* server, NimBLEConnInfo& info) {
  const uint16_t h = info.getConnHandle();
  peersChange([&](BlePeers& p) { p.add(h); p.setEncrypted(h, info.isEncrypted()); });
  _linkChanged = true;                        // logged from update(): a print here can stall the BLE host task
  // Relaxed connection parameters: 30-50 ms interval with slave latency 6 and a
  // 4 s supervision timeout. The radio wakes for a fraction of the events a
  // default (often 7.5-15 ms, latency 0) connection uses, yet key presses are
  // still delivered within ~200 ms.
  if (server) server->updateConnParams(h, 24, 40, 6, 400);
  _advWantFast = false;                       // findable for the second central, at the cheap rate
  _advDirty = true;                           // the controller stopped advertising when this link formed
}

void BleKeyboardManager::onDisconnect(NimBLEServer*, NimBLEConnInfo& info, int reason) {
  const uint16_t h = info.getConnHandle();
  peersChange([&](BlePeers& p) { p.remove(h); });
  _lastDiscReason = reason;
  _linkChanged = true;
  if (_pairingActive) _finishPairing(h, false);
  _advWantFast = true;                        // quick reconnect window, then back to slow advertising
  _advDirty = true;
}

void BleKeyboardManager::_finishPairing(uint16_t conn, bool ok) {
  if (!_pairingActive || (_pairConn != BLE_NO_CONN && _pairConn != conn)) return;   // another link: not our prompt
  _pairingOk = ok;
  _confirmWaiting = false;
  _pairingActive = false;
  _pairingDone = true;                        // the UI leaves the pairing screen
}

uint32_t BleKeyboardManager::onPassKeyDisplay() {
  // Fallback ONLY — called if the connecting device doesn't support
  // Numeric Comparison (rare; only very old BLE stacks). With
  // BLE_HS_IO_DISPLAY_YESNO set, modern phones/laptops go through
  // onConfirmPassKey() below instead, where the Security Manager (not us)
  // picks the code. esp_random() is the ESP32 hardware TRNG — fine for a
  // display passkey, not used as a crypto key.
  uint32_t pin = 100000 + (esp_random() % 900000);
  _passkey = pin;
  _pairConn = BLE_NO_CONN;            // NimBLE does not say which link this is
  _pairingDone = false;
  _pairingActive = true; // main.cpp picks this up and shows the pairing screen
  return pin;
}

void BleKeyboardManager::onConfirmPassKey(NimBLEConnInfo& connInfo, uint32_t pass_key) {
  // Numeric Comparison path (the normal case on modern phones/laptops).
  // pass_key here is the code the Security Manager generated — this is
  // the value that must match what's shown on the peer's screen, so we
  // display exactly this, not a code we generate ourselves.
  _passkey = pass_key;
  _pairConn = connInfo.getConnHandle();
  _pairingDone = false;
  _pairingActive = true; // main.cpp shows the same pairing screen as before

  // Without a Pair button (legacy UI) we confirm our side here. The device has no way to see
  // what the phone is displaying, so it can't meaningfully compare — the
  // real security check is the user visually comparing both screens and
  // tapping "Pair" on the phone side. If that code doesn't match, the
  // phone user simply won't confirm and the phone-side pairing fails.
  if (_needConfirm) { _confirmWaiting = true; return; }   // confirmPairing() answers; NimBLE times out otherwise
  NimBLEDevice::injectConfirmPasskey(connInfo, true);
}

void BleKeyboardManager::confirmPairing() {
  if (!_confirmWaiting || !_server || !_stackUp || _pairConn == BLE_NO_CONN) return;
  _confirmWaiting = false;
  NimBLEDevice::injectConfirmPasskey(_server->getPeerInfoByHandle(_pairConn), true);
}

void BleKeyboardManager::onAuthenticationComplete(NimBLEConnInfo& info) {
  const uint16_t h = info.getConnHandle();
  bool enc = info.isEncrypted();
  // MITM set on our side does not stop a peer with no screen or buttons from falling back to "Just Works", which
  // never asks for the Pair tap. Refuse such a link and forget its key.
  if (OS_CFG_LINK_REQUIRE_MITM && enc && !info.isAuthenticated()) {
    Serial.println("[BLE] unauthenticated pairing refused");
    NimBLEDevice::deleteBond(info.getIdAddress());
    enc = false;                               // handled as a failed pairing below
  }
  peersChange([&](BlePeers& p) { p.setEncrypted(h, enc); });
  _finishPairing(h, enc);                     // a bonded reconnect shows no prompt, so reports nothing
  if (!enc) NimBLEDevice::getServer()->disconnect(h);
}

bool BleKeyboardManager::consumePairingDone() {
  if (!_pairingDone) return false;
  _pairingDone = false;
  return true;
}

void BleKeyboardManager::cancelPairing() {
  if (!_server || !_stackUp) return;
  if (_pairingActive && _pairConn != BLE_NO_CONN) {
    _server->disconnect(_pairConn);           // only the link that is pairing; the other one stays
  } else {
    for (auto handle : _server->getPeerDevices()) _server->disconnect(handle);
  }
  _pairingActive = false;
  _confirmWaiting = false;
}

// ═══════════════════════════════════════════════════════════════════════════════
//  Domain-sync service
// ═══════════════════════════════════════════════════════════════════════════════
// The write callback runs on the NimBLE host task — kept tiny and
// non-blocking (just a bounded copy + a flag) so it can't stall the BLE
// stack. The actual vault lookup + typing happens in update(), which
// main.cpp's loop() polls every tick, same pattern as the pairing screen.
void BleKeyboardManager::SyncDomainCallbacks::onWrite(NimBLECharacteristic* c, NimBLEConnInfo& ci) {
  if (ci.isEncrypted()) _owner->_handleSyncWrite(c->getValue(), ci.getConnHandle());
}

void BleKeyboardManager::PasskeyRequestCallbacks::onWrite(NimBLECharacteristic* c, NimBLEConnInfo& ci) {
  if (ci.isEncrypted()) _owner->_handlePasskeyWrite(c->getValue(), ci.getConnHandle());
}

void BleKeyboardManager::_handlePasskeyWrite(const std::string& json, uint16_t conn) {
  if (_passkeyPending) return;               // do not overwrite a request that is being read
  _passkeyFrom = conn;
  size_t n = json.size();
  if (n >= sizeof(_passkeyRequestBuf)) n = sizeof(_passkeyRequestBuf) - 1;
  memcpy(_passkeyRequestBuf, json.data(), n);
  _passkeyRequestBuf[n] = '\0';
  _passkeyPending = true;
}

void BleKeyboardManager::_notifyPasskeyResponse(const char* json) {
  if (!_passkeyResponseChar || !_stackUp || _passkeyFrom == BLE_NO_CONN) return;
  _passkeyResponseChar->notify((const uint8_t*)json, strlen(json), _passkeyFrom);
}

// Wire schema (all JSON, ASCII, well under one BLE MTU):
//
//   CREATE request:  {"op":"create","domain":"...","userId":"...","credId":"<b64url>"}
//   CREATE response: {"op":"create","ok":true,"credId":"...","pub":"<b64url pubkey>"}
//                 or {"op":"create","ok":false,"err":"..."}
//
//   SIGN request:    {"op":"sign","credId":"<b64url>","hash":"<b64url sha256 digest>"}
//                    -- the bridge computes SHA-256(authenticatorData ||
//                    clientDataHash) on the extension side and sends only
//                    the 32-byte digest, keeping the payload small and
//                    keeping WebAuthn's CBOR/attestation assembly out of
//                    the firmware entirely.
//   SIGN response:   {"op":"sign","ok":true,"credId":"...","sig":"<b64url r||s>"}
//                 or {"op":"sign","ok":false,"err":"..."}
void BleKeyboardManager::_processPasskeyRequest() {
  if (!_passkeyPending) return;

  JsonDocument reqDoc;
  DeserializationError err = deserializeJson(reqDoc, _passkeyRequestBuf);
  memset(_passkeyRequestBuf, 0, sizeof(_passkeyRequestBuf));  // consumed -- clear it
  _passkeyPending = false;                  // only now may the write callback fill the buffer again

  if (err) {
    _notifyPasskeyResponse("{\"ok\":false,\"err\":\"bad_json\"}");
    return;
  }
  JsonObject req = reqDoc.as<JsonObject>();
  const char* op = req["op"] | "";

  if (!_vault) {
    _notifyPasskeyResponse("{\"ok\":false,\"err\":\"no_vault\"}");
    return;
  }
  if (_vault->locked()) {                    // no new passkeys and no signatures from a locked vault
    _notifyPasskeyResponse("{\"ok\":false,\"err\":\"locked\"}");
    return;
  }

  if (strcmp(op, "create") == 0) {
    const char* domain = req["domain"] | "";
    const char* userId = req["userId"] | "";
    const char* credId = req["credId"] | "";

    char pubB64[PASSKEY_PUBLIC_KEY_LEN];
    bool ok = _vault->generateAndAddPasskey(domain, userId, credId, pubB64, sizeof(pubB64));

    JsonDocument respDoc;
    respDoc["op"] = "create";
    respDoc["ok"] = ok;
    if (ok) {
      respDoc["credId"] = credId;
      respDoc["pub"] = pubB64;
    } else {
      respDoc["err"] = "generate_failed";
    }
    char out[320];
    serializeJson(respDoc, out, sizeof(out));
    _notifyPasskeyResponse(out);
    return;
  }

  if (strcmp(op, "sign") == 0) {
    const char* credId = req["credId"] | "";
    const char* hashB64 = req["hash"] | "";

    uint8_t hash[PasskeyManager::SHA256_HASH_LEN];
    size_t hashLen = PasskeyManager::base64urlDecode(hashB64, strlen(hashB64), hash, sizeof(hash));

    JsonDocument respDoc;
    respDoc["op"] = "sign";
    if (hashLen != PasskeyManager::SHA256_HASH_LEN) {
      respDoc["ok"] = false;
      respDoc["err"] = "bad_hash";
    } else {
      uint8_t sig[PasskeyManager::P256_SIGNATURE_LEN];
      bool ok = _vault->signWithPasskey(credId, hash, sig);
      respDoc["ok"] = ok;
      if (ok) {
        char sigB64[92];  // 64 raw bytes -> ~86 base64url chars + NUL
        PasskeyManager::base64urlEncode(sig, sizeof(sig), sigB64, sizeof(sigB64));
        respDoc["credId"] = credId;
        respDoc["sig"] = sigB64;
      } else {
        respDoc["err"] = "sign_failed";
      }
    }
    char out[256];
    serializeJson(respDoc, out, sizeof(out));
    _notifyPasskeyResponse(out);
    return;
  }

  _notifyPasskeyResponse("{\"ok\":false,\"err\":\"unknown_op\"}");
}

void BleKeyboardManager::_handleSyncWrite(const std::string& domain, uint16_t conn) {
  if (_syncPending) return;
  _syncFrom = conn;
  size_t n = domain.size();
  if (n >= sizeof(_syncDomainBuf)) n = sizeof(_syncDomainBuf) - 1;
  memcpy(_syncDomainBuf, domain.data(), n);
  _syncDomainBuf[n] = '\0';
  _syncPending = true;
}

void BleKeyboardManager::_notifySyncStatus(const char* status) {
  if (!_syncStatusChar || !_stackUp || _syncFrom == BLE_NO_CONN) return;
  _syncStatusChar->notify((const uint8_t*)status, strlen(status), _syncFrom);
}

// Advertising intervals are in 0.625 ms units.
//   fast: 100-150 ms   (used for 30 s after boot / pairing / a disconnect)
//   slow: 1000-1500 ms (steady state — cheap, still reconnects within ~1-2 s)
static const uint16_t ADV_FAST_MIN = 160, ADV_FAST_MAX = 240;
static const uint16_t ADV_SLOW_MIN = 1600, ADV_SLOW_MAX = 2400;
static const uint32_t ADV_FAST_WINDOW_MS = 12000;   // v5.7: 12 s burst (was 30) — battery

void BleKeyboardManager::_startAdvertising(bool fast) {
  if (_tearingDown) return;
  if (!_discoverable) return;                 // Bluetooth is switched off: never advertise (also after a disconnect)
  NimBLEAdvertising* adv = NimBLEDevice::getAdvertising();
  if (!adv) return;
  adv->stop();
  adv->setMinInterval(fast ? ADV_FAST_MIN : ADV_SLOW_MIN);
  adv->setMaxInterval(fast ? ADV_FAST_MAX : ADV_SLOW_MAX);
  _advFast = fast;
  if (fast) _advFastUntil = millis() + ADV_FAST_WINDOW_MS;
  const bool ok = adv->start();
  Serial.printf("[BLE] advertising %s (%s), internal heap free %u\n", ok ? "started" : "FAILED", fast ? "fast" : "slow",
                (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
}

void BleKeyboardManager::_serviceAdvertising() {
  if (!_stackUp || !_server || _tearingDown) return;
  NimBLEAdvertising* adv = NimBLEDevice::getAdvertising();
  if (!adv) return;
  if (!_discoverable) { if (adv->isAdvertising()) adv->stop(); return; }
  if (_server->getConnectedCount() >= BLE_PEER_SLOTS) return;        // no free slot
  const uint32_t now = millis();
  if (_advDirty) { _advDirty = false; _advTryAt = now; _startAdvertising(_advWantFast); return; }
  if (_advFast && (int32_t)(now - _advFastUntil) >= 0) { _advTryAt = now; _startAdvertising(false); return; }
  if (!adv->isAdvertising() && (uint32_t)(now - _advTryAt) >= 3000) { _advTryAt = now; _startAdvertising(false); }  // retry
}

void BleKeyboardManager::update() {
  osRadio.tick(millis());                  // restores the stack after AP / Dashboard
  _serviceAdvertising();
  if (!_stackUp) return;
  if (_linkChanged) {
    _linkChanged = false;
    Serial.printf("[BLE] link change (last disconnect reason %d)\n", _lastDiscReason);
    logLinks();
  }
  _processPasskeyRequest();

  if (!_syncPending) return;
  bool found = false;
  const uint16_t kb = keyboardConn();
  // Type only for the computer that is the keyboard host: nobody can make the watch type into someone else's screen.
  const BlePaste check = blePasteCheck(!_vault || _vault->locked(), kb, _syncFrom);   // never type from a locked vault
  if (check == BlePaste::Ok) {
    int n = _vault->count();
    for (int i = 0; i < n; i++) {
      VaultEntry e = _vault->entryAt(i);
      if (!e.deleted && bleDomainMatches(e.site, _syncDomainBuf)) {
        found = true;
        _notifySyncStatus("FOUND");
        // Give the bridge/extension a moment to see the status notify and
        // finish focusing the target field before keystrokes start landing —
        // BLE HID types into whatever the OS currently has focused.
        delay(150);
        typeTo(kb, e.pass);
        break;
      }
    }
  }
  static const char* const WHY[] = { "no matching site", "vault locked", "no keyboard host", "requester is not the keyboard host" };
  Serial.printf("[BLE] paste request from handle %u (keyboard host %u): %s\n", (unsigned)_syncFrom, (unsigned)kb,
                found ? "typed" : WHY[(int)check]);
  if (check == BlePaste::Locked && _vault) { _unlockHint = true; _notifySyncStatus("LOCKED"); }
  else if (!found) _notifySyncStatus("NOT_FOUND");

  // Best-effort: this buffer briefly held a hostname, not a secret, but
  // clearing it keeps the "nothing lingers longer than it needs to" habit
  // consistent with the rest of this codebase.
  memset(_syncDomainBuf, 0, sizeof(_syncDomainBuf));
  _syncPending = false;                     // last: the write callback waits for this
}
// ═══════════════════════════════════════════════════════════════════════════════
//  v5.4: end() + resume() — BLE suspend/restore for AP mode coexistence
// ═══════════════════════════════════════════════════════════════════════════════
//  WiFi + BLE share the same 2.4GHz radio on the ESP32-S3. Leaving BLE
//  advertising/connected while bringing up a SoftAP causes coexistence
//  arbitration resets (see study_securekey_dynamic_password.md §1.5 —
//  SecureKey hit this exact issue and fixed it with the same suspend/
//  restore pattern). The AP mode tears BLE down before softAP() and
//  restores it after softAPdisconnect().
//
//  end(): stops advertising, disconnects any connected client, de-inits
//  the NimBLE stack. The HID service + characteristics are freed.
//
//  resume(): re-runs begin() with the cached device name. The user may
//  need to re-pair if the bonding info was lost, but NimBLE-Arduino 2.x
//  persists bonds in NVS by default so usually no re-pair is needed.
// ═══════════════════════════════════════════════════════════════════════════════
void BleKeyboardManager::end() {
  if (_resumeTask) {                    // a resume() is still starting the stack: give it a moment, never race it
    for (int i = 0; i < 80 && _resumeTask; i++) delay(50);
    if (_resumeTask) { Serial.println("[BLE] end(): stack start-up is stuck, skipping teardown"); return; }
  }
  _tearingDown = true;                  // disconnect callbacks during the stop must not restart advertising
  _stackUp = false;                     // from this instant isConnected() reports false and never touches _server
  // Stop advertising. We skip explicit per-client disconnects because
  // NimBLE-Arduino 2.x's NimBLEServer API for peer iteration changed
  // across minor versions (getPeerIDs vs getPeerInfo by index), and
  // the deinit() call below tears down the entire stack anyway — any
  // connected client will see a connection drop, which is the desired
  // behavior when entering AP mode.
  if (_server) {
    NimBLEDevice::stopAdvertising();
  }
  // v5.4.7: H7 fix — delete the HID device + characteristics BEFORE
  // deinit(). NimBLEDevice::deinit() frees the internal stack but
  // doesn't delete the objects we allocated with `new`. Without this,
  // every AP-mode cycle leaked the NimBLEHIDDevice + its characteristics.
  if (_hid) {
    delete _hid;
    _hid = nullptr;
  }
  // De-init the NimBLE stack. Frees the heap allocated by init() and
  // disconnects any connected clients as part of teardown.
  // v6.3 ROOT-CAUSE FIX of the BLE memory leak: deinit() WITHOUT clearAll keeps the
  // NimBLEServer (with every service/characteristic created in begin()) and the
  // advertising object alive. createServer() then returns that SAME server, so each
  // resume() piled another HID service, another sync service and more advertising
  // UUIDs on top ("Data length exceeded", heap falling ~2 KB per cycle until
  // BLE_INIT malloc failed). deinit(true) deletes server + advertising so the next
  // begin() starts from a clean slate.
  NimBLEDevice::deinit(false);          // stop the host + controller
  if (!NimBLEDevice::isInitialized()) { // only when the stack is PROVABLY down is it safe to delete the
    NimBLEDevice::deinit(true);         // server/advertising objects (no host task can still reference them)
  } else {
    Serial.println("[BLE] WARNING: nimble_port_stop() did not complete; keeping the old server objects");
  }

  if (VL_HAVE(ventuno_ble_on_stack_down)) VL_HOOK(ventuno_ble_on_stack_down());
  // Clear our state — the server was deleted above.
  _server = nullptr;
  _input = nullptr;
  _syncDomainChar = nullptr;
  _syncStatusChar = nullptr;
  _passkeyRequestChar = nullptr;
  _passkeyResponseChar = nullptr;
  peersChange([](BlePeers& p) { p.clear(); });
  _pairingActive = false;
  _pairingDone = false;
  _syncPending = false;
  _passkeyPending = false;
  memset(_passkeyRequestBuf, 0, sizeof(_passkeyRequestBuf));
  _advDirty = false;
  _tearingDown = false;
  // NOTE: _deviceName is intentionally kept — resume() uses it.
}

bool BleKeyboardManager::resume() {
  if (_deviceName[0] == '\0') {
    // BLE was never begun — nothing to resume.
    return false;
  }
  if (_stackUp || _resumeTask) return true;            // already up / already starting
  _resumeStartMs = millis();
  // The handle is stored by FreeRTOS BEFORE the worker can run, so a worker that fails at once cannot leave
  // a stale handle behind (which made every later resume() a silent no-op).
  if (xTaskCreatePinnedToCore(_resumeEntry, "ble_resume", 8192, this, 2, (TaskHandle_t*)&_resumeTask, 0) != pdPASS) {
    _resumeTask = nullptr;
    Serial.println("[BLE] resume(): could not create the worker task");
    return false;
  }
  return true;
}

void BleKeyboardManager::_resumeEntry(void* p) {
  BleKeyboardManager* self = (BleKeyboardManager*)p;
  uint32_t t0 = millis();
  bool ok = self->begin(self->_deviceName);
  Serial.printf("[BLE] resume %s after %u ms\n", ok ? "OK" : "FAILED", (unsigned)(millis() - t0));
  self->_resumeTask = nullptr;
  vTaskDelete(nullptr);
}


// ── v6.3: live connection state + soft on/off ────────────────────────────────
bool BleKeyboardManager::isConnected() const {
  // _stackUp is cleared at the START of end(), before anything is torn down, so the UI task can
  // never dereference a server that is being deleted. The live count then removes the stale-flag
  // problem ("Paired" after the phone left).
  NimBLEServer* s = _server;
  return _stackUp && s != nullptr && s->getConnectedCount() > 0;
}

void BleKeyboardManager::setDiscoverable(bool on) {
  _discoverable = on;                         // remembered even when the stack is down
  if (VL_HAVE(ventuno_ble_on_discoverable)) VL_HOOK(ventuno_ble_on_discoverable(on));
  if (!_stackUp || !_server) return;          // stack is down (AP/Dashboard): resume() is the way back
  if (on) {
    _startAdvertising(true);                  // fast burst first, then slow
    return;
  }
  NimBLEDevice::stopAdvertising();
  std::vector<uint16_t> peers = _server->getPeerDevices();
  for (uint16_t h : peers) _server->disconnect(h);
  _pairingActive = false;
  _syncPending = false;
}
