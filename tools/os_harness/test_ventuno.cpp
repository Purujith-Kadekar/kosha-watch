// VentunoQ link: the board demo's test cases (watch_demo/tests/test_watch_v2.py) with byte vectors produced by its
// protocol_v2.py, plus mirror / ops / alarm / widget behaviour. Build: make -f Makefile.ventuno logic
#include "os/os_util.h"
#include "os/os_events.h"
#include "os/os_storage.h"
#include "os/os_time.h"
#include "os/os_port.h"
#include "os/ventuno_frames.h"
#include "os/ventuno_link.h"
#include "os/task_mirror.h"
#include "os/widget_store.h"
#include "os/alarm_engine.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <string>
#include <vector>

extern uint32_t g_os_ms; extern int64_t g_os_utc;
static int g_fail = 0, g_pass = 0;
#define CHECK(c) do { if (c) g_pass++; else { g_fail++; printf("  FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); } } while (0)
#define SECTION(n) printf("[%s]\n", n)
typedef std::vector<uint8_t> Bytes;

static Bytes unhex(const char* h) { Bytes b; for (; h[0] && h[1]; h += 2) { unsigned v; sscanf(h, "%2x", &v); b.push_back((uint8_t)v); } return b; }
static void fresh_fs(const char* tag) {
  char cmd[240]; snprintf(cmd, sizeof cmd, "rm -rf /tmp/osfs_%s && mkdir -p /tmp/osfs_%s/lfs /tmp/osfs_%s/sd", tag, tag, tag); if (system(cmd)) exit(2);
  char p[100]; snprintf(p, sizeof p, "/tmp/osfs_%s/lfs", tag); os_fs_set_root(p);
  snprintf(p, sizeof p, "/tmp/osfs_%s/sd", tag); os_fs_set_sd_root(p);
}
struct Radio : VlTransport {
  bool conn = true; std::vector<Bytes> acks; std::string ops;
  bool connected() override { return conn; }
  bool notifyAck(const uint8_t* d, size_t n) override { acks.emplace_back(d, d + n); return true; }
  bool notifyOps(const uint8_t* d, size_t n) override { ops.append((const char*)d, n); return true; }
  bool notifyVoice(const uint8_t*, size_t) override { return true; }
  int count(const char* s) const { int n = 0; for (size_t p = ops.find(s); p != std::string::npos; p = ops.find(s, p + 1)) n++; return n; }
};

// DATA.../END frames exactly as board_demo.push_snapshot builds them (MTU 247 -> 239 bytes per frame)
static std::vector<Bytes> frames_of(const std::string& js, bool widgets = false) {
  static uint8_t out[20000]; static size_t lens[100];
  size_t nf = vl_build_stream(widgets ? VL_F_WDATA : VL_F_DATA, widgets ? VL_F_WEND : VL_F_END, (const uint8_t*)js.data(), js.size(), 239, out, sizeof out, lens, 100);
  std::vector<Bytes> v; size_t off = 0;
  for (size_t i = 0; i < nf; i++) { v.emplace_back(out + off, out + off + lens[i]); off += lens[i]; }
  return v;
}
static void pump(int n = 8) { for (int i = 0; i < n; i++) { g_os_ms += 250; ventunoLink.service(); } }
static void send(const std::vector<Bytes>& f, bool widgets = false) {
  for (auto& x : f) widgets ? ventunoLink.rxWidgets(x.data(), x.size()) : ventunoLink.rxData(x.data(), x.size());
  pump(3);                                                 // the loop task takes at most 32 frames per pass
}

static std::string task(const std::string& id, const std::string& title, bool done = false) {
  return "{\"id\":\"" + id + "\",\"title\":\"" + title + "\",\"date\":\"2026-11-21\",\"time\":\"\",\"end\":\"\",\"done\":" + (done ? "true" : "false") + ",\"src\":\"cloud\"}";
}
static std::string alarm(const std::string& id, const std::string& kind, const std::string& next, bool en = true) {
  return "{\"id\":\"" + id + "\",\"label\":\"5 variable KMap\",\"type\":\"reminder\",\"kind\":\"" + kind + "\",\"time\":\"20:00\",\"date\":\"2026-12-06\",\"weekdays\":0,\"melody\":6,\"enabled\":" +
         (en ? "true" : "false") + ",\"next\":\"" + next + "\",\"src\":\"cloud\"}";
}
static std::string snap(int rev, const std::vector<std::string>& t, const std::vector<std::string>& a) {
  std::string s = "{\"alarms\":["; for (size_t i = 0; i < a.size(); i++) s += (i ? "," : "") + a[i];
  s += "],\"rev\":" + std::to_string(rev) + ",\"tasks\":["; for (size_t i = 0; i < t.size(); i++) s += (i ? "," : "") + t[i];
  return s + "],\"v\":1}";                                  // key order as json.dumps(sort_keys=True)
}

int main() {
  fresh_fs("ventuno"); g_os_utc = 1796783990;
  Radio R; VentunoLink& L = ventunoLink; CHECK(L.begin(&R, "7.1"));

  // ───────────── ported demo cases ─────────────
  SECTION("demo: crc reference");
  CHECK(os_crc32((const uint8_t*)"123456789", 9) == 0xCBF43926u);

  const std::string wj = "{\"v\":2,\"weather\":{\"temp_c\":22.7}}";
  std::vector<Bytes> golden = {unhex("20000001007b2276223a322c2277656174686572223a7b2274656d705f63223a32322e377d7d"), unhex("2101000100890898ae21000000")};
  SECTION("demo: widget roundtrip");
  { VlReassembler r(VL_F_WDATA, VL_F_WEND, 2048); CHECK(r.init());
    CHECK(frames_of(wj, true) == golden);                   // our board simulator emits the demo's exact bytes
    CHECK(r.feed(golden[0].data(), golden[0].size(), 0) == VlResult::Pending);
    CHECK(r.feed(golden[1].data(), golden[1].size(), 0) == VlResult::Complete && std::string((const char*)r.data(), r.length()) == wj); }
  SECTION("demo: widget rejects bad crc");
  { VlReassembler r(VL_F_WDATA, VL_F_WEND, 2048); r.init(); Bytes bad = golden[1]; bad[5] ^= 0xFF;
    r.feed(golden[0].data(), golden[0].size(), 0);
    CHECK(r.feed(bad.data(), bad.size(), 0) == VlResult::Rejected && r.lastReject() == VlReject::CrcMismatch); }
  SECTION("demo: widget rejects duplicate");
  { VlReassembler r(VL_F_WDATA, VL_F_WEND, 2048); r.init(); auto f = frames_of(std::string(600, 'x'), true); f.insert(f.begin() + 1, f[0]);
    int rejected = 0; for (auto& x : f) rejected += r.feed(x.data(), x.size(), 0) == VlResult::Rejected;
    CHECK(rejected == 1 && r.lastReject() == VlReject::Duplicate); }          // one NAK per transfer, not one per frame
  SECTION("demo: voice frames");
  { uint8_t pcm[1024]; for (int i = 0; i < 1024; i++) pcm[i] = (uint8_t)i;
    uint32_t crc = os_crc32(pcm, 1024); uint8_t f[244];
    CHECK(vl_build_voice_start(f, sizeof f, 7, 16000, 5, crc) == 16 && Bytes(f, f + 16) == unhex("1007000000803e0000010500264c0bb7"));
    CHECK(vl_build_voice_chunk(f, sizeof f, 7, 0, pcm, 237) == 244 && Bytes(f, f + 7) == unhex("11070000000000"));
    CHECK(vl_build_voice_end(f, sizeof f, 7, 5, crc, 1024) == 15 && Bytes(f, f + 15) == unhex("12070000000500264c0bb700040000")); }
  SECTION("demo: voice ack");
  { Bytes a = unhex("82012a000000"); bool ok = false; uint32_t id = 0;
    CHECK(vl_parse_vack(a.data(), a.size(), &ok, &id) && ok && id == 42);
    Bytes big = unhex("8201b985116b"); CHECK(vl_parse_vack(big.data(), 6, &ok, &id) && id == 1796310457u);   // out/demo_all.json
    CHECK(!vl_parse_vack(a.data(), 4, &ok, &id));
    L.rxVoiceCtl(a.data(), a.size()); pump(1); CHECK(L.takeVoiceAck(&ok, &id) && ok && id == 42 && !L.takeVoiceAck(&ok, &id)); }

  // ───────────── snapshot, ACK, PING ─────────────
  SECTION("snapshot + ACK");
  L.onConnected();
  const std::string s1 = snap(67, {task("Ld326f87a6f8", "cli todo"), task("t12", "offline todo", true)},
                                  {alarm("V6639ad72cd0", "once", "2026-12-06T20:00"), alarm("r3", "daily", "2026-12-09T08:00"), alarm("r4", "weekly", "2026-12-12T09:30")});
  send(frames_of(s1));
  CHECK(taskMirror.rev() == 67 && taskMirror.taskCount() == 2 && taskMirror.alarmCount() == 3);
  CHECK(!R.acks.empty() && R.acks.back() == unhex("81014300000002000300"));              // mock_watch.ack_snapshot(True,67,2,3)
  { OsTask t; CHECK(taskMirror.findTask("Ld326f87a6f8", &t) && !strcmp(t.title, "cli todo") && !t.done);
    OsAlarmRec a; CHECK(taskMirror.findAlarm("r3", &a) && a.repeat == OsRepeat::Daily);
    CHECK(taskMirror.findAlarm("r4", &a) && a.repeat == OsRepeat::Weekly && taskMirror.findAlarm("V6639ad72cd0", &a) && a.repeat == OsRepeat::Once); }
  { char info[200]; L.infoJson(info, sizeof info); CHECK(strstr(info, "\"name\":\"VentunoWatch\"") && strstr(info, "\"rev\":67") && strstr(info, ("\"bytes\":" + std::to_string(s1.size())).c_str())); }
  { size_t n = R.acks.size(); uint8_t ping = VL_F_PING; L.rxData(&ping, 1); pump(1); CHECK(R.acks.size() == n + 1 && R.acks.back() == unhex("81014300000002000300")); }

  SECTION("broken transfers: one ACK ok=0, old data kept");
  { const std::string s2 = snap(68, {task("a", std::string(40, 'q')), task("b", std::string(40, 'w')), task("c", "3"), task("d", "4")}, {alarm("z", "once", "")});
    auto good = frames_of(s2); CHECK(good.size() >= 4);
    auto attempt = [&](std::vector<Bytes> f, VlReject want) { size_t n = R.acks.size(); send(f);
      CHECK(taskMirror.rev() == 67 && taskMirror.taskCount() == 2); CHECK(R.acks.size() == n + 1 && R.acks.back()[1] == 0);
      CHECK(R.acks.back()[2] == 67 && L.lastSnapshotReject() == want); };
    { auto f = good; f.erase(f.begin() + 1); attempt(f, VlReject::Gap); }
    { auto f = good; f.insert(f.begin() + 1, f[0]); attempt(f, VlReject::Duplicate); }
    { auto f = good; f[1][3] ^= 1; attempt(f, VlReject::CountChange); }
    { auto f = good; f[1][8] ^= 0x20; attempt(f, VlReject::CrcMismatch); }
    { auto f = good; f.back()[9] ^= 1; attempt(f, VlReject::LengthMismatch); }
    { std::vector<Bytes> f = {good.back()}; attempt(f, VlReject::NoStart); }
    // half a transfer, then silence: one NAK after the stall timeout
    { size_t n = R.acks.size(); L.rxData(good[0].data(), good[0].size()); pump(1); g_os_ms += VL_STALL_MS + 10; pump(2); CHECK(R.acks.size() == n + 1 && R.acks.back()[1] == 0 && taskMirror.rev() == 67); }
    // disconnect mid-transfer discards it; the next complete one is accepted
    { L.rxData(good[0].data(), good[0].size()); L.onDisconnected(); L.onConnected(); send(good); CHECK(taskMirror.rev() == 68 && taskMirror.taskCount() == 4); } }
  const char* bad[] = {"not json", "{\"rev\":1,\"tasks\":{},\"alarms\":[]}", "{\"v\":2,\"rev\":1,\"tasks\":[],\"alarms\":[]}",
    "{\"rev\":1,\"tasks\":[{\"id\":5,\"title\":\"numeric id\"}],\"alarms\":[]}", "{\"rev\":1,\"tasks\":[{\"id\":\"a\\\"b\",\"title\":\"x\"}],\"alarms\":[]}",
    "{\"rev\":1,\"tasks\":[{\"id\":\"a\",\"title\":\"x\"},{\"id\":\"a\",\"title\":\"y\"}],\"alarms\":[]}"};
  for (const char* b : bad) { size_t n = R.acks.size(); send(frames_of(b)); CHECK(taskMirror.rev() == 68 && R.acks.size() == n + 1 && R.acks.back()[1] == 0); }

  SECTION("largest planner, long and blank titles");
  { std::vector<std::string> t, a; std::string uni; for (int i = 0; i < 40; i++) uni += "\xE0\xA4\x95";      // 120 bytes of Devanagari
    for (int i = 0; i < 32; i++) { t.push_back(task("Ld326f87a6" + std::to_string(100 + i), i == 0 ? "" : uni)); a.push_back(alarm("V6639ad72c" + std::to_string(100 + i), "weekly", "2027-01-05T20:00")); }
    std::string big = snap(70, t, a); printf("  (%zu bytes)\n", big.size()); CHECK(big.size() > 8192 && big.size() <= VL_SNAPSHOT_MAX);
    send(frames_of(big)); CHECK(taskMirror.rev() == 70 && taskMirror.taskCount() == 32 && taskMirror.alarmCount() == 32);
    OsTask x; CHECK(taskMirror.findTask("Ld326f87a6100", &x) && !strcmp(x.title, "(untitled)"));
    CHECK(taskMirror.findTask("Ld326f87a6101", &x) && strlen(x.title) == 45);                  // cut on a character boundary
    CHECK(taskMirror.loadFromFlash() && taskMirror.rev() == 70 && taskMirror.taskCount() == 32);
    std::vector<std::string> over = t; over.push_back(task("x33", "one too many")); send(frames_of(snap(71, over, a))); CHECK(taskMirror.rev() == 70); }

  // ───────────── ops ─────────────
  SECTION("ops: exact lines, delete never crosses lists");
  const std::vector<std::string> bt = {task("V1", "alpha"), task("V2", "beta")};
  const std::vector<std::string> ba = {alarm("V1", "once", "2027-01-01T08:00"), alarm("V2", "daily", "2027-01-02T08:00")};
  send(frames_of(snap(80, bt, ba))); pump();
  R.ops.clear();
  CHECK(L.deleteAlarm("V1") && R.ops == "{\"op\":\"alarm.del\",\"id\":\"V1\"}\n");
  CHECK(taskMirror.findTask("V1", nullptr) && !taskMirror.findAlarm("V1", nullptr));
  R.ops.clear();
  CHECK(L.deleteTask("V2") && R.ops == "{\"op\":\"task.del\",\"id\":\"V2\"}\n");
  CHECK(!taskMirror.findTask("V2", nullptr) && taskMirror.findAlarm("V2", nullptr));
  R.ops.clear();
  CHECK(L.setTaskDone("V1", true) && R.ops == "{\"op\":\"task.done\",\"id\":\"V1\"}\n");
  CHECK(L.setAlarmEnabled("V2", false) && R.count("{\"op\":\"alarm.off\",\"id\":\"V2\"}\n") == 1);
  CHECK(!L.setTaskDone("nope", true) && !L.deleteAlarm("nope"));
  CHECK(L.pendingChanges() == 4);                                                            // sent, but nothing proves it yet

  SECTION("ops: a stale snapshot cannot undo them; a fresh one confirms them");
  send(frames_of(snap(81, bt, ba)));                                                          // board has not applied anything yet
  { OsTask t; CHECK(R.acks.back()[1] == 1 && R.acks.back()[6] == 2 && R.acks.back()[8] == 2);  // ACK counts the snapshot, not the overlay
    CHECK(taskMirror.findTask("V1", &t) && t.done && !taskMirror.findTask("V2", nullptr) && !taskMirror.findAlarm("V1", nullptr) && L.pendingChanges() == 4); }
  R.ops.clear(); pump(12); CHECK(R.count("\"want\"") == 1);                                   // asks once for a snapshot showing them
  g_os_ms += VL_OP_RESEND_MS; R.ops.clear(); send(frames_of(snap(82, bt, ba))); pump(4);
  CHECK(R.count("task.done") == 1 && R.count("alarm.del") == 1);                              // unreflected: sent again
  send(frames_of(snap(83, {task("V1", "alpha", true)}, {alarm("V2", "daily", "", false)})));
  CHECK(L.pendingChanges() == 0 && L.refusedChanges() == 0);
  // never reflected: dropped after the give-up time, the board wins
  send(frames_of(snap(84, bt, ba))); CHECK(L.setTaskDone("V1", true)); pump();
  g_os_ms += VL_OP_GIVEUP_MS + 1; send(frames_of(snap(85, bt, ba)));
  { OsTask t; CHECK(L.pendingChanges() == 0 && L.refusedChanges() == 1 && taskMirror.findTask("V1", &t) && !t.done); }

  SECTION("ops: offline and across a reboot");
  R.conn = false; L.onDisconnected(); pump(1); R.ops.clear();
  CHECK(L.setTaskDone("V1", true) && L.setTaskDone("V1", false) && L.setTaskDone("V1", true) && L.deleteAlarm("V2"));
  CHECK(R.ops.empty() && L.pendingChanges() == 2);                                            // coalesced per item
  { OpsQueue q; q.load(); CHECK(q.count() >= 2 && q.pending() == 2); }                        // on flash
  CHECK(L.begin(&R, "7.1"));                                                                   // "reboot"
  { OsTask t; CHECK(taskMirror.findTask("V1", &t) && t.done && !taskMirror.findAlarm("V2", nullptr) && L.pendingChanges() == 2); }
  R.conn = true; L.onConnected(); pump(1); CHECK(R.ops.empty());                              // board not listening yet
  pump(20);
  CHECK(R.count("{\"op\":\"task.done\",\"id\":\"V1\"}") == 1 && R.count("{\"op\":\"alarm.del\",\"id\":\"V2\"}") == 1 && R.count("widget.refresh") == 1);
  L.onConnected(); pump(20);                                                                   // the second "secured" event
  { OpsQueue q; q.load(); int refresh = 0; for (int i = 0; i < q.count(); i++) refresh += strstr(q.at(i), "widget.refresh") != nullptr; CHECK(refresh == 0); }
  { OsTasksGlance g; L.glance(&g); CHECK(g.synced && g.pending == 1 && g.waiting == 2 && g.count == 1 && !strcmp(g.top[0].id, "V2") && g.haveAlarm && !strcmp(g.alarmLabel, "5 variable KMap")); }

  // ───────────── alarms ─────────────
  SECTION("alarms: daily + weekly ring once, then the next occurrence");
  { fresh_fs("ventuno_al"); R.conn = false; alarmEngine.load(); OpsQueue q; q.load(); L.begin(&R, "7.1");
    auto put = [&](int rev, const char* dn, const char* wn) { send(frames_of(snap(rev, {}, {alarm("r3", "daily", dn), alarm("r4", "weekly", wn)}))); };
    put(90, "2026-12-09T08:00", "2026-12-09T09:00");
    int64_t d0, w0; os_parse_local_datetime("2026-12-09T08:00", &d0); os_parse_local_datetime("2026-12-09T09:00", &w0);
    OsAlarmDecision d[4];
    CHECK(alarmEngine.poll(d0 - 1, d, 4) == 0);
    CHECK(alarmEngine.poll(d0, d, 4) == 1 && !strcmp(d[0].key, "r3") && !d[0].missed && d[0].repeat == OsRepeat::Daily);
    CHECK(alarmEngine.poll(w0, d, 4) == 1 && !strcmp(d[0].key, "r4") && d[0].repeat == OsRepeat::Weekly);
    CHECK(alarmEngine.poll(w0 + 60, d, 4) == 0);
    alarmEngine.load(); CHECK(alarmEngine.poll(w0 + 120, d, 4) == 0);                           // no re-ring after reboot
    put(91, "2026-12-09T08:00", "2026-12-09T09:00"); CHECK(alarmEngine.poll(w0 + 130, d, 4) == 0);  // same snapshot again: silent
    put(92, "2026-12-10T08:00", "2026-12-16T09:00"); alarmEngine.prune();                       // the board's `want` answer
    CHECK(alarmEngine.poll(d0 + 86400, d, 4) == 1 && !strcmp(d[0].key, "r3"));
    CHECK(alarmEngine.poll(w0 + 7 * 86400, d, 4) >= 1);
    // many occurrences without anyone calling prune(): a live record must never be pushed out and ring twice
    for (int i = 0; i < 100; i++) { char nx[24]; snprintf(nx, sizeof nx, "2027-%02d-%02dT08:00", 1 + i / 28, 1 + i % 28);
      put(100 + i, nx, "2027-12-01T09:00"); int64_t t; os_parse_local_datetime(nx, &t); CHECK(alarmEngine.poll(t, d, 4) >= 1); CHECK(alarmEngine.poll(t + 1, d, 4) == 0); } }

  // ───────────── widgets ─────────────
  SECTION("widgets");
  { fresh_fs("ventuno_w"); L.begin(&R, "7.1"); R.conn = true; L.onConnected(); pump(1);
    const char* w = "{\"clock\":\"2026-12-03T20:35:00+0530\",\"counts\":{\"done\":0,\"tasks\":4},\"focus\":{\"events\":3,\"focus_pct\":66.7,\"off_task\":1},\"next\":null,\"rev\":67,\"v\":2,"
                    "\"weather\":{\"at\":\"2026-12-03T20:30\",\"city\":\"Bengaluru\",\"condition\":\"clear skies\",\"humidity\":71,\"ok\":true,\"temp_c\":22.7,\"wind_kmh\":14.3}}";
    uint32_t seq0 = widgetStore.get().seq; send(frames_of(w, true), true);
    OsWidgets o = widgetStore.get();
    CHECK(o.have && o.rev == 67 && o.seq == seq0 + 1 && o.weather.ok && o.weather.windKmh == 14 && o.focus.have && o.focus.focusPct == 67 && !o.next.have && o.counts.tasks == 4);
    int64_t local; os_parse_local_datetime("2026-12-03T20:35:00", &local);
    CHECK(o.boardClockLocal == local + (int64_t)(os_time_tz_minutes() - 330) * 60);             // +0530 converted to the watch's zone
    send(frames_of(w, true), true); CHECK(widgetStore.get().seq == seq0 + 2);                    // same rev, still a new commit
    size_t n = R.acks.size(); auto f = frames_of(w, true); f.back()[5] ^= 0xFF; send(f, true);
    CHECK(R.acks.size() == n + 1 && R.acks.back()[1] == 0 && widgetStore.get().seq == seq0 + 2);  // NAK, last good kept
    CHECK(widgetStore.loadFromFlash() && widgetStore.get().rev == 67 && widgetStore.get().boardClockLocal == 0); }  // a stored clock must not set the RTC

  SECTION("INFO crc, widget ACK");
  { fresh_fs("ventuno_add"); g_os_utc = 1796783990; OpsQueue q; q.load(); CHECK(L.begin(&R, "7.4")); R.conn = true; L.onConnected(); pump(20);
    const std::string s = snap(10, {task("t1", "board task")}, {}); send(frames_of(s));
    char info[200]; L.infoJson(info, sizeof info);
    CHECK(strstr(info, ("\"crc\":" + std::to_string(os_crc32((const uint8_t*)s.data(), s.size())) + "}").c_str()));
    const Bytes last = R.acks.back(); size_t n = R.acks.size(); send(frames_of("{\"rev\":3}", true), true);
    CHECK(R.acks.size() == n + 1 && R.acks.back() == last);                                   // ok=1, snapshot numbers
  }

  SECTION("watch-made items: sent at once, resent on each link and PING, dropped once the board has them");
  { R.ops.clear(); CHECK(L.addTask("Pay bill"));
    CHECK(R.count("\"op\":\"task.add\",\"id\":\"w~") == 1 && R.count("\"title\":\"Pay bill\"") == 1 && R.count("bootstrap") == 0);
    R.ops.clear(); CHECK(L.addReminder("Demo", 9 * 60, false));
    CHECK(R.count("\"op\":\"alarm.add\"") == 1 && R.count("\"label\":\"Demo\",\"time\":\"09:00\"") == 1 && R.count("\"kind\":\"once\"") == 1 && R.count("\"next\":") == 1);
    R.conn = false; L.onDisconnected(); pump(1); R.ops.clear(); CHECK(L.addTask("offline one") && R.ops.empty());
    R.conn = true; L.onConnected(); pump(20);
    CHECK(R.count("task.add") == 2 && R.count("alarm.add") == 1 && R.count("\"bootstrap\":true") == 3);
    R.ops.clear(); pump(20); CHECK(R.count(".add") == 0);                                     // once per link
    uint8_t ping = VL_F_PING; L.rxData(&ping, 1); pump(4); CHECK(R.count("task.add") == 2 && R.count("alarm.add") == 1);
    // the longest title the keyboard can make still fits one notification
    R.ops.clear(); CHECK(L.addReminder(std::string(47, '"').c_str(), 600, true));
    CHECK(R.count("alarm.add") == 1 && R.ops.size() <= VL_OPS_ADD_MAX + 1 && R.ops.back() == '\n');
    // local reminder dates, to build the board's answer
    OsAlarmRec a; CHECK(taskMirror.alarmAt(0, &a)); OsLocal lt = os_local_from_seconds(a.nextLocal); char nx[24];
    snprintf(nx, sizeof nx, "%04d-%02d-%02dT%02d:%02d", lt.year, lt.month, lt.day, lt.hour, lt.minute);
    // ticked on the watch before the board answered
    OsTask t; CHECK(taskMirror.taskAt(0, &t) && !strcmp(t.title, "Pay bill") && L.setTaskDone(t.id, true));
    R.ops.clear();
    send(frames_of(snap(11, {"{\"id\":\"L1\",\"title\":\"Pay bill\",\"done\":false}"},
      {"{\"id\":\"L2\",\"label\":\"Demo\",\"time\":\"09:00\",\"kind\":\"once\",\"enabled\":true,\"next\":\"" + std::string(nx) + "\"}"}))); pump(4);
    CHECK(taskMirror.localTaskCount() == 1 && taskMirror.localAlarmCount() == 1);              // the two matches are gone
    CHECK(taskMirror.findTask("L1", &t) && t.done && R.count("{\"op\":\"task.done\",\"id\":\"L1\"}") == 1);
    CHECK(taskMirror.loadFromFlash() && taskMirror.localTaskCount() == 1 && taskMirror.localAlarmCount() == 1);
    // never dropped before it was offered to the board
    R.conn = false; L.onDisconnected(); pump(1); CHECK(L.addTask("Pay bill") && taskMirror.localTaskCount() == 2);
    CHECK(taskMirror.commit("{\"rev\":12,\"tasks\":[{\"id\":\"L1\",\"title\":\"Pay bill\"}],\"alarms\":[]}", strlen("{\"rev\":12,\"tasks\":[{\"id\":\"L1\",\"title\":\"Pay bill\"}],\"alarms\":[]}"), nullptr, 0) == OsCommit::Ok);
    taskMirror.reconcileLocal(nullptr, nullptr); CHECK(taskMirror.localTaskCount() == 2);
  }

  os_events_pump();
  printf("\n%d passed, %d failed\n", g_pass, g_fail);
  return g_fail ? 1 : 0;
}
