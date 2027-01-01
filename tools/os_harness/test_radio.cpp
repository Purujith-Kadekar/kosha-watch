// Host tests for include/ble_policy.h (board role, keyboard target, domain match) and os_radio.
#include "ble_policy.h"
#include "os/os_radio.h"
#include "mode_policy.h"
#include <stdio.h>

static int pass = 0, fail = 0;
#define CHECK(c) do { if (c) pass++; else { fail++; printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)

struct FakeBle : OsRadioBle {
  bool up = true, busy = false, disc = true, endSticks = false;
  int ends = 0, resumes = 0, failResumes = 0;
  bool isRunning() const override { return up; }
  void end() override { ends++; if (!endSticks) up = false; }
  bool resume() override { resumes++; if (failResumes > 0) { failResumes--; return false; } up = true; return true; }
  bool resumeBusy() const override { return busy; }
  void setDiscoverable(bool on) override { disc = on; }
};

static void run(OsRadio& r, uint32_t from, uint32_t to) { for (uint32_t t = from; t <= to; t += 50) r.tick(t); }

int main() {
  { BlePeers p;                                         // board first, then PC
    p.add(1); p.setEncrypted(1, true); p.setSub(1, BLE_SUB_HID, true);   // Linux grabs the keyboard by itself
    p.setSub(1, BLE_SUB_OPS, true);
    CHECK(p.board() == 1); CHECK(p.keyboard() == BLE_NO_CONN);
    p.add(2); p.setEncrypted(2, true); p.setSub(2, BLE_SUB_HID, true);
    CHECK(p.board() == 1); CHECK(p.keyboard() == 2); CHECK(p.count() == 2);
    p.remove(2); CHECK(p.board() == 1);                 // PC leaving does not drop the board
    p.remove(1); CHECK(p.board() == BLE_NO_CONN); CHECK(p.count() == 0); }
  { BlePeers p;                                         // PC first is not the board
    p.add(5); p.setEncrypted(5, true); p.setSub(5, BLE_SUB_HID, true);
    CHECK(p.board() == BLE_NO_CONN); CHECK(p.keyboard() == 5);
    p.add(6); p.setEncrypted(6, true); p.setSub(6, BLE_SUB_HID, true);
    CHECK(p.keyboard() == 5);                           // a later central cannot steal the keyboard
    p.remove(5); CHECK(p.keyboard() == 6); }
  { BlePeers p;                                         // unencrypted squatter, then writes
    p.add(1); p.setSub(1, BLE_SUB_OPS, true); CHECK(p.board() == 1); CHECK(!p.encrypted(1));
    p.add(2); p.setSub(2, BLE_SUB_ACK, true); CHECK(p.board() == 1);
    p.setEncrypted(2, true); CHECK(p.board() == 2);     // encrypted subscriber replaces it
    p.add(3); p.setEncrypted(3, true); p.offerBoard(3); CHECK(p.board() == 2);
    p.claimBoard(3); CHECK(p.board() == 3);             // a write takes over
    p.remove(3); CHECK(p.board() == 2); }               // falls back to a remaining subscriber
  { BlePeers p;
    p.add(1); p.setSub(1, BLE_SUB_HID, true); CHECK(p.keyboard() == BLE_NO_CONN);   // unencrypted never types
    p.setEncrypted(1, true); CHECK(p.keyboard() == 1);
    p.setSub(1, BLE_SUB_HID, false); CHECK(p.keyboard() == BLE_NO_CONN);
    p.add(1); CHECK(p.count() == 1); p.add(2); p.add(3); p.add(4); CHECK(p.count() == BLE_PEER_SLOTS);
    CHECK(!p.subscribed(4, BLE_SUB_HID)); p.claimBoard(4); CHECK(p.board() == BLE_NO_CONN); }

  CHECK(bleDomainMatches("github.com", "github.com"));
  CHECK(bleDomainMatches("GitHub.com", "www.github.com"));
  CHECK(bleDomainMatches("www.github.com", "github.com"));
  CHECK(!bleDomainMatches("github.com", "notgithub.com"));
  CHECK(!bleDomainMatches("www.google.com", "com"));
  CHECK(!bleDomainMatches("com", "google.com"));
  CHECK(bleDomainMatches("router", "Router"));
  CHECK(!bleDomainMatches("", "a.com"));

  { OsRadio r; FakeBle b; r.bind(&b);                   // AP cycle, 20 times
    uint32_t t = 0;
    for (int i = 0; i < 20; i++) {
      CHECK(r.acquire(OsRadioUser::Ap)); r.release(OsRadioUser::Ap);
      run(r, t, t + 2000); t += 3000; CHECK(b.up && b.disc && !r.restorePending());
    }
    CHECK(b.ends == 20 && b.resumes == 20); }
  { OsRadio r; FakeBle b; r.bind(&b);                   // Dashboard -> AP: no start/stop in between
    r.acquire(OsRadioUser::Dashboard); r.release(OsRadioUser::Dashboard); r.tick(0); r.tick(100);
    r.acquire(OsRadioUser::Ap); run(r, 200, 5000); CHECK(!b.up && b.resumes == 0);
    r.release(OsRadioUser::Dashboard); run(r, 5000, 8000); CHECK(!b.up);   // not held: no effect
    r.release(OsRadioUser::Ap); run(r, 8000, 10000); CHECK(b.up && b.resumes == 1 && b.ends == 1); }
  { OsRadio r; FakeBle b; r.bind(&b); b.failResumes = 3; // failed restores are retried and reported once
    r.acquire(OsRadioUser::Ap); r.release(OsRadioUser::Ap);
    run(r, 0, 1200); CHECK(b.resumes == 1 && !b.up);
    run(r, 1250, 40000); CHECK(b.up && b.resumes == 4 && !r.restorePending());
    CHECK(r.takeFailure()); CHECK(!r.takeFailure()); }
  { OsRadio r; FakeBle b; r.bind(&b);                   // user had Bluetooth off
    CHECK(r.setBluetooth(false)); CHECK(!b.disc);
    r.acquire(OsRadioUser::Ap); CHECK(!r.setBluetooth(true)); r.release(OsRadioUser::Ap);
    run(r, 0, 5000); CHECK(!b.up && b.resumes == 0);
    CHECK(r.setBluetooth(true)); run(r, 5000, 5100); CHECK(b.up && b.disc && b.resumes == 1); }
  { OsRadio r; FakeBle b; r.bind(&b); b.endSticks = true; // end() gave up
    CHECK(!r.acquire(OsRadioUser::Ap)); r.release(OsRadioUser::Ap); run(r, 0, 3000); CHECK(b.resumes == 0 && !r.restorePending()); }

  { OsRadio r; FakeBle b; r.bind(&b); b.up = false; b.busy = true;   // end() gave up on a stuck start-up
    b.endSticks = true; CHECK(!r.acquire(OsRadioUser::Ap)); CHECK(b.ends == 1); }

  { OsRadio r; FakeBle b; r.bind(&b);                   // off and left off stops the stack; on brings it back
    r.setBluetooth(false); run(r, 0, 14000); CHECK(b.up && b.ends == 0);
    run(r, 14050, 16000); CHECK(!b.up && b.ends == 1);
    run(r, 16050, 60000); CHECK(b.ends == 1 && b.resumes == 0);
    r.setBluetooth(true); CHECK(r.starting()); run(r, 60050, 60200); CHECK(b.up && b.resumes == 1 && !r.starting()); }
  { OsRadio r; FakeBle b; r.bind(&b);                   // a quick off/on never tears it down
    r.setBluetooth(false); run(r, 0, 5000); r.setBluetooth(true); run(r, 5050, 40000); CHECK(b.ends == 0 && b.up); }
  { OsRadio r; FakeBle b; r.bind(&b); b.up = false; b.failResumes = 100;   // the UI stops saying "Starting"
    r.setBluetooth(true); run(r, 0, 10000); CHECK(!r.starting() && r.restorePending()); }

  CHECK(blePasteCheck(true, 2, 2) == BlePaste::Locked);             // locked wins, whoever asks
  CHECK(blePasteCheck(true, BLE_NO_CONN, 2) == BlePaste::Locked);
  CHECK(blePasteCheck(false, BLE_NO_CONN, 2) == BlePaste::NoKeyboard);
  CHECK(blePasteCheck(false, 1, 2) == BlePaste::NotKeyboardHost);
  CHECK(blePasteCheck(false, 2, 2) == BlePaste::Ok);

  { enum class M { Ble, Ap, Dash }; M q = M::Ble; bool v = false;
    modeQueueRequest(M::Ble, M::Ap, q, v); CHECK(v && q == M::Ble);   // "stop" while AP is starting
    modeQueueRequest(M::Ap, M::Ap, q, v);  CHECK(!v);                 // then "AP" again: the queued stop is dropped
    CHECK(modeAfterFailure(M::Dash, M::Ap, M::Ble, false) == M::Dash);
    CHECK(modeAfterFailure(M::Dash, M::Ap, M::Ble, true) == M::Ble);  // the fallback failed too
    CHECK(modeAfterFailure(M::Ble, M::Ap, M::Ble, false) == M::Ble);
    CHECK(modeAfterFailure(M::Ap, M::Ap, M::Ble, false) == M::Ble); }

  printf("%d passed, %d failed\n", pass, fail);
  return fail ? 1 : 0;
}
