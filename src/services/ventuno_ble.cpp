// NimBLE binding of the Ventuno companion service. It rides on the SAME NimBLE server as the HID keyboard and the
// vault sync service (one stack, one pairing UI, one bond table). Device only — compiles to nothing on the host.
//
// SECURITY (OS_CFG_LINK_REQUIRE_ENC=1, default):
//   * every WRITABLE characteristic needs an ENCRYPTED link (NimBLE answers "insufficient encryption" and the central
//     pairs; BlueZ does this automatically),
//   * INFO needs an encrypted link to be read,
//   * we NEVER notify (task titles, ops, voice audio) until the link is encrypted — notifications have no per-
//     characteristic security in ATT, so the transport enforces it.
//   OS_CFG_LINK_REQUIRE_MITM=1 additionally demands an AUTHENTICATED pairing (numeric comparison); needs a board that
//   can confirm a passkey. With Just-Works pairing the link is encrypted but not protected against a MITM at pairing time.
#include "os/os_config.h"
#include "os/os_port.h"
#if OS_DEVICE
#include <NimBLEDevice.h>
#include "os/ventuno_link.h"
#include "os/os_security.h"
#include <string.h>
#include "ble_policy.h"

#ifndef OS_CFG_LINK_REQUIRE_MITM
#define OS_CFG_LINK_REQUIRE_MITM 0
#endif
#if OS_CFG_LINK_REQUIRE_ENC && OS_CFG_LINK_REQUIRE_MITM
  #define VL_W   (NIMBLE_PROPERTY::WRITE | NIMBLE_PROPERTY::WRITE_NR | NIMBLE_PROPERTY::WRITE_ENC | NIMBLE_PROPERTY::WRITE_AUTHEN)
  #define VL_W1  (NIMBLE_PROPERTY::WRITE | NIMBLE_PROPERTY::WRITE_ENC | NIMBLE_PROPERTY::WRITE_AUTHEN)
  #define VL_R   (NIMBLE_PROPERTY::READ | NIMBLE_PROPERTY::READ_ENC | NIMBLE_PROPERTY::READ_AUTHEN)
#elif OS_CFG_LINK_REQUIRE_ENC
  #define VL_W   (NIMBLE_PROPERTY::WRITE | NIMBLE_PROPERTY::WRITE_NR | NIMBLE_PROPERTY::WRITE_ENC)
  #define VL_W1  (NIMBLE_PROPERTY::WRITE | NIMBLE_PROPERTY::WRITE_ENC)
  #define VL_R   (NIMBLE_PROPERTY::READ | NIMBLE_PROPERTY::READ_ENC)
#else
  #define VL_W   (NIMBLE_PROPERTY::WRITE | NIMBLE_PROPERTY::WRITE_NR)
  #define VL_W1  (NIMBLE_PROPERTY::WRITE)
  #define VL_R   (NIMBLE_PROPERTY::READ)
#endif

namespace {
class Bt : public VlTransport, public NimBLECharacteristicCallbacks {
public:
  NimBLECharacteristic *data = nullptr, *ack = nullptr, *ops = nullptr, *info = nullptr, *voice = nullptr, *widgets = nullptr, *vctl = nullptr;
  // The board's connection; set only while it is (when required) encrypted. Other centrals never count.
  volatile uint16_t conn = BLE_NO_CONN;

  bool usable() const {
    if (conn == BLE_NO_CONN) return false;
    if (OS_CFG_LINK_ONLY_WHEN_UNLOCKED && !osSecurity.unlocked()) return false;
    return true;
  }
  bool connected() override { return usable(); }
  // false = not sent, keep it: not subscribed yet, MTU not raised yet (it would be cut short), or stack busy.
  bool push(NimBLECharacteristic* c, uint8_t sub, const uint8_t* d, size_t n) {
    const uint16_t h = conn;
    if (!usable() || !c || !bleLinkSubscribed(h, sub)) return false;
    NimBLEServer* s = NimBLEDevice::getServer();
    if (!s || n + 3 > s->getPeerMTU(h)) return false;
    return c->notify(d, n, h);
  }
  bool notifyAck(const uint8_t* d, size_t n) override { return push(ack, BLE_SUB_ACK, d, n); }
  bool notifyOps(const uint8_t* d, size_t n) override { return push(ops, BLE_SUB_OPS, d, n); }
  bool notifyVoice(const uint8_t* d, size_t n) override { return push(voice, BLE_SUB_VOICE, d, n); }

  void onSubscribe(NimBLECharacteristic* c, NimBLEConnInfo& ci, uint16_t v) override {
    const uint8_t bit = c == ack ? BLE_SUB_ACK : c == ops ? BLE_SUB_OPS : c == voice ? BLE_SUB_VOICE : 0;
    if (bit) bleLinkSubscribe(ci.getConnHandle(), bit, v & 1);
  }
  void onWrite(NimBLECharacteristic* c, NimBLEConnInfo& ci) override {
    if (OS_CFG_LINK_REQUIRE_ENC && !ci.isEncrypted()) return;               // defence in depth; the ENC flag already refuses
    bleLinkBoardWrite(ci.getConnHandle());                                   // may move the board role; before the data
    if (OS_CFG_LINK_ONLY_WHEN_UNLOCKED && !osSecurity.unlocked()) return;
    const NimBLEAttValue& v = c->getValue();
    if (c == data) ventunoLink.rxData(v.data(), v.size());
    else if (c == widgets) ventunoLink.rxWidgets(v.data(), v.size());
    else if (c == vctl) ventunoLink.rxVoiceCtl(v.data(), v.size());
  }
  void onRead(NimBLECharacteristic* c, NimBLEConnInfo& ci) override {
    if (c != info) return;
    bleLinkBoardRead(ci.getConnHandle());
    char b[200]; int n = ventunoLink.infoJson(b, sizeof b); if (n > 0) c->setValue((const uint8_t*)b, (size_t)n);
  }
};
Bt bt;
}

// ── called by BleKeyboardManager (weak no-op versions live there for non-OS builds) ──
void ventuno_ble_attach(NimBLEServer* server) {
  NimBLEDevice::setMTU(VL_MTU);
  NimBLEService* s = server->createService(VL_UUID_SERVICE);
  bt.data    = s->createCharacteristic(VL_UUID_DATA,      VL_W);
  bt.ack     = s->createCharacteristic(VL_UUID_ACK,       NIMBLE_PROPERTY::NOTIFY);
  bt.ops     = s->createCharacteristic(VL_UUID_OPS,       NIMBLE_PROPERTY::NOTIFY);
  bt.info    = s->createCharacteristic(VL_UUID_INFO,      VL_R);
  bt.voice   = s->createCharacteristic(VL_UUID_VOICE,     NIMBLE_PROPERTY::NOTIFY);
  bt.widgets = s->createCharacteristic(VL_UUID_WIDGETS,   VL_W);
  bt.vctl    = s->createCharacteristic(VL_UUID_VOICE_CTL, VL_W1);
  for (NimBLECharacteristic* c : {bt.data, bt.ack, bt.ops, bt.info, bt.voice, bt.widgets, bt.vctl}) c->setCallbacks(&bt);
  // 128-bit UUID: it does not fit next to the name and HID UUID, so NimBLE puts it in the scan response.
  NimBLEDevice::getAdvertising()->addServiceUUID(VL_UUID_SERVICE);
  ventunoLink.setAdvertising(true);
}
void ventuno_ble_on_board(uint16_t conn) {
  if (bt.conn != BLE_NO_CONN) ventunoLink.onDisconnected();     // drops half-received transfers of the old link
  bt.conn = conn;
  if (conn != BLE_NO_CONN) ventunoLink.onConnected();           // once per board link, after it is secure
  os_logf("[link] board %s (handle %d)", conn == BLE_NO_CONN ? "gone" : "connected", conn == BLE_NO_CONN ? -1 : (int)conn);
}
void ventuno_ble_on_discoverable(bool on)     { ventunoLink.setAdvertising(on); }
void ventuno_ble_on_stack_down() {
  if (bt.conn != BLE_NO_CONN) ventunoLink.onDisconnected();
  bt.conn = BLE_NO_CONN;
  bt.data = bt.ack = bt.ops = bt.info = bt.voice = bt.widgets = bt.vctl = nullptr;   // freed with the server
  ventunoLink.setAdvertising(false);
}
VlTransport* ventuno_ble_transport()          { return &bt; }
void os_link_forget_bonds() {
  if (!NimBLEDevice::isInitialized()) return;                   // no host, no bond store to talk to
  NimBLEDevice::deleteAllBonds();
  if (NimBLEServer* s = NimBLEDevice::getServer())              // forgotten peers must not stay connected
    for (uint16_t h : s->getPeerDevices()) s->disconnect(h);
}
#endif
