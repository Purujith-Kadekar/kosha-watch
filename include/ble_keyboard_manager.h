#pragma once
// ═══════════════════════════════════════════════════════════════════════════════
//  ble_keyboard_manager.h — BLE HID keyboard + domain-sync service over NimBLE
// ═══════════════════════════════════════════════════════════════════════════════
// Uses NimBLEHIDDevice with a standard USB HID keyboard report descriptor,
// so it actually enumerates as a keyboard on Windows/macOS/Android/iOS.
//
// Also hosts a second, custom GATT service ("sync service") on the same
// server so the Python bridge / browser extension can ask the device to
// type a password for a given hostname. The extension NEVER receives the
// plaintext password over BLE — it only gets a FOUND/NOT_FOUND status
// notification. The device types the password itself via the HID service,
// straight into whatever field the OS currently has focused. See
// setVault()/update() below.
#include <Arduino.h>
#include <NimBLEDevice.h>
#include <NimBLEHIDDevice.h>
#include <string>
#include "vault_manager.h"
#include "ble_policy.h"
#include "os/os_radio.h"

class BleKeyboardManager : public NimBLEServerCallbacks, public OsRadioBle {
public:
  bool begin(const char* deviceName);

  // v5.4: Tear down the BLE stack (for AP mode — WiFi + BLE share the
  // 2.4GHz radio, leaving BLE on during AP causes coexistence arbitration
  // resets, especially on battery). Safe to call even if BLE was never
  // initialized — does nothing in that case.
  void end() override;

  // v5.4: Re-initialize BLE after end() was called. Uses the same
  // device name as the previous begin() call (cached). Returns false
  // if BLE was never begun (no cached name).
  // v6.5: ASYNCHRONOUS. NimBLEDevice::init() ends with `while (!m_synced) delay(1)` — an
  // unbounded wait if the host never syncs. Called on the main loop (AP stop -> restoreBLE) it
  // froze the whole mode switch on "Stopping AP mode" forever. resume() now starts a worker
  // task and returns at once; if the stack never comes up only that task is stuck, the UI,
  // the modes and the power logic keep running. Poll resumeBusy()/isRunning().
  bool resume() override;
  bool resumeBusy() const override { return _resumeTask != nullptr && (uint32_t)(millis() - _resumeStartMs) < 12000; }   // after 12 s the UI stops waiting (the worker may still be stuck)

  // LIVE connection state straight from the NimBLE server (v6.3). It used to be a
  // flag set in onConnect()/cleared in onDisconnect(); any missed callback left it
  // true forever, so the control panel kept saying "Paired" after the phone left or
  // un-paired. The stack's own connection count cannot go stale.
  bool isConnected() const;          // ANY link (board or PC)
  bool keyboardReady() const;        // a host that can actually receive keystrokes

  // True while the NimBLE stack is up (even if not advertising).
  bool isRunning() const override { return _stackUp; }

  // "Bluetooth off/on" for the user toggle WITHOUT tearing the stack down:
  // off = stop advertising + drop every link, on = advertise again. A full
  // deinit()/init() per toggle is what exhausted internal RAM (stress test:
  // 51 KB -> 51 bytes, then a BT-controller panic). end()/resume() remain for
  // the modes that really need the RAM back (AP, Dashboard).
  void setDiscoverable(bool on) override;
  void typeString(const char* s);
  void sendEnter();
  void sendTab();

  // Pairing UI — main.cpp polls these each loop() tick to drive the
  // BLE pairing screen off the real NimBLE passkey callback.
  bool pairingActive() const { return _pairingActive; }
  bool consumePairingDone();     // returns true once, then clears the flag
  uint32_t pairingPasskey() const { return _passkey; }
  bool pairingSucceeded() const { return _pairingOk; }   // valid after consumePairingDone()
  void cancelPairing();          // disconnect any in-progress link
  // A UI with a Pair button calls requirePairConfirm(true) once; without it the watch side accepts by itself.
  void requirePairConfirm(bool on) { _needConfirm = on; }
  bool pairingNeedsConfirm() const { return _confirmWaiting; }
  void confirmPairing();         // the user tapped Pair

  // Domain-sync — lets a paired PC/extension trigger autofill by hostname
  // without ever seeing the password itself.
  void setVault(VaultManager* vault) { _vault = vault; }
  void update();  // call every loop() tick; services pending sync requests
  // True once after a paste request was refused because the vault is locked: the UI tells the user.
  bool consumeUnlockHint() { const bool h = _unlockHint; _unlockHint = false; return h; }
  void logLinks() const;   // serial only: why there is (or is not) a keyboard host

private:
  // NimBLEServerCallbacks overrides
  void onConnect(NimBLEServer* server, NimBLEConnInfo& info) override;
  void onDisconnect(NimBLEServer* server, NimBLEConnInfo& info, int reason) override;
  uint32_t onPassKeyDisplay() override;             // fallback: old Passkey Entry devices only
  void onConfirmPassKey(NimBLEConnInfo& connInfo, uint32_t pass_key) override; // Numeric Comparison
  void onAuthenticationComplete(NimBLEConnInfo& info) override;

  bool sendReport(uint16_t conn, uint8_t modifier, uint8_t keycode);
  void typeTo(uint16_t conn, const char* s);
  uint16_t keyboardConn() const;
  void _finishPairing(uint16_t conn, bool ok);

  // HID input report: records which link subscribed to keystrokes.
  class InputCallbacks : public NimBLECharacteristicCallbacks {
    void onSubscribe(NimBLECharacteristic*, NimBLEConnInfo& connInfo, uint16_t subValue) override;
  };
  InputCallbacks _inputCallbacks;

  // Write callback for the domain-sync characteristic. Kept as a tiny
  // nested class (rather than a free function) so it can carry an owner
  // pointer back to this manager — NimBLE callback objects don't take
  // user context args.
  class SyncDomainCallbacks : public NimBLECharacteristicCallbacks {
  public:
    explicit SyncDomainCallbacks(BleKeyboardManager* owner) : _owner(owner) {}
    void onWrite(NimBLECharacteristic* c, NimBLEConnInfo& connInfo) override;
  private:
    BleKeyboardManager* _owner;
  };

  // Write callback for the passkey-request characteristic. Same
  // owner-pointer pattern as SyncDomainCallbacks above.
  class PasskeyRequestCallbacks : public NimBLECharacteristicCallbacks {
  public:
    explicit PasskeyRequestCallbacks(BleKeyboardManager* owner) : _owner(owner) {}
    void onWrite(NimBLECharacteristic* c, NimBLEConnInfo& connInfo) override;
  private:
    BleKeyboardManager* _owner;
  };

  void _handleSyncWrite(const std::string& domain, uint16_t conn);
  void _notifySyncStatus(const char* status);

  void _handlePasskeyWrite(const std::string& json, uint16_t conn);
  void _notifyPasskeyResponse(const char* json);
  void _processPasskeyRequest();  // called from update() -- does the actual crypto/vault work

  NimBLEServer* _server = nullptr;

  // Advertising power policy: a short FAST burst (quick reconnect / pairing),
  // then SLOW advertising (~1 s). Continuous fast advertising keeps the radio
  // busy and was a large part of the BLE battery drain.
  bool     _advFast = false;
  volatile uint32_t _resumeStartMs = 0;
  volatile bool _linkChanged = false;             // set by NimBLE callbacks, printed by update()
  volatile int  _lastDiscReason = 0;
  volatile TaskHandle_t _resumeTask = nullptr;   // worker running begin() after resume()
  static void _resumeEntry(void* self);
  volatile bool _stackUp = false;       // true only between a successful begin() and the start of end()
  volatile bool _discoverable = true;   // false = user switched Bluetooth off (stack may still be up)
  uint32_t _advFastUntil = 0;
  void _startAdvertising(bool fast);
  void _serviceAdvertising();   // called from update(): the only place that (re)starts advertising at run time
  volatile bool _advDirty = false;   // a link came or went (set on the NimBLE task)
  volatile bool _advWantFast = false;
  volatile bool _tearingDown = false;
  uint32_t _advTryAt = 0;
  NimBLEHIDDevice* _hid = nullptr;
  NimBLECharacteristic* _input = nullptr;

  volatile bool _pairingActive = false;
  bool _needConfirm = false;
  volatile bool _confirmWaiting = false;
  volatile bool _pairingDone = false;
  volatile uint32_t _passkey = 0;
  volatile bool _pairingOk = false;
  volatile uint16_t _pairConn = BLE_NO_CONN;
  volatile uint16_t _syncFrom = BLE_NO_CONN;      // only the requester gets the reply
  volatile uint16_t _passkeyFrom = BLE_NO_CONN;

  VaultManager* _vault = nullptr;
  NimBLECharacteristic* _syncDomainChar = nullptr;
  NimBLECharacteristic* _syncStatusChar = nullptr;
  SyncDomainCallbacks _syncCallbacks{this};
  volatile bool _syncPending = false;
  bool _unlockHint = false;                        // loop task only
  char _syncDomainBuf[64] = {0};

  // Passkey create/sign channel -- same sync service, two more
  // characteristics. Request/response are both small JSON blobs (well
  // under a negotiated BLE MTU of ~185+ bytes; see _processPasskeyRequest
  // for the exact schema).
  NimBLECharacteristic* _passkeyRequestChar = nullptr;
  NimBLECharacteristic* _passkeyResponseChar = nullptr;
  PasskeyRequestCallbacks _passkeyCallbacks{this};
  volatile bool _passkeyPending = false;
  char _passkeyRequestBuf[256] = {0};

  // v5.4: Cached device name for resume() after AP-mode teardown.
  // 32 chars matches NimBLE's max device name length.
  char _deviceName[32] = {0};
};
