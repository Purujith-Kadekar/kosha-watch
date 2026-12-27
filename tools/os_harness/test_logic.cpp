// Host unit tests for the OS logic layer (no LVGL). Build/run: see Makefile target `logic`.
#include "os/os_util.h"
#include "os/os_events.h"
#include "os/os_storage.h"
#include "os/os_media.h"
#include "os/os_time.h"
#include "os/ventuno_frames.h"
#include "os/task_mirror.h"
#include "os/widget_store.h"
#include "os/ops_queue.h"
#include "os/ventuno_link.h"
#include "os/alarm_engine.h"
#include "os/os_security.h"
#include "os/os_unlock.h"
#include "os/voice_notes.h"
#include <stdio.h>
#include <string.h>
#include <string>
#include <vector>
#include <stdlib.h>
#include <sys/stat.h>

extern uint32_t g_os_ms; extern int64_t g_os_utc;
static int g_fail = 0, g_pass = 0;
#define CHECK(c) do { if (c) g_pass++; else { g_fail++; printf("  FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); } } while (0)
#define SECTION(n) printf("[%s]\n", n)

static void fresh_fs(const char* tag) {
  char cmd[200]; snprintf(cmd, sizeof cmd, "rm -rf /tmp/osfs_%s && mkdir -p /tmp/osfs_%s/lfs /tmp/osfs_%s/sd", tag, tag, tag); system(cmd);
  char p[100]; snprintf(p, sizeof p, "/tmp/osfs_%s/lfs", tag); os_fs_set_root(p);
  snprintf(p, sizeof p, "/tmp/osfs_%s/sd", tag); os_fs_set_sd_root(p);
  snprintf(p, sizeof p, "/tmp/osfs_%s/mp3", tag); os_fs_set_media_root(p); os_media_set_mounted(true);
  { char c[200]; snprintf(c, sizeof c, "mkdir -p %s", p); if (system(c)) {} }
}
static std::string hex(const uint8_t* b, size_t n) { std::string s; char t[3]; for (size_t i = 0; i < n; i++) { snprintf(t, 3, "%02x", b[i]); s += t; } return s; }

// ── board simulator + fake transport ────────────────────────────────────────
struct FakeT : VlTransport {
  bool conn = true; bool voiceBusy = false; int voiceBusyEvery = 0, voiceCalls = 0;
  std::vector<std::vector<uint8_t>> acks, voice; std::string ops;
  bool connected() override { return conn; }
  bool notifyAck(const uint8_t* d, size_t n) override { acks.emplace_back(d, d + n); return true; }
  bool notifyOps(const uint8_t* d, size_t n) override { ops.append((const char*)d, n); return true; }
  bool notifyVoice(const uint8_t* d, size_t n) override {
    voiceCalls++; if (voiceBusyEvery && voiceCalls % voiceBusyEvery == 0) return false;
    voice.emplace_back(d, d + n); return true; }
};
static void push_stream(VentunoLink& L, bool widgets, uint32_t rev, const std::string& js, int corrupt = 0) {
  static uint8_t out[16384]; static size_t lens[200];
  std::string body = js;
  (void)rev;
  size_t nf = vl_build_stream(widgets ? VL_F_WDATA : VL_F_DATA, widgets ? VL_F_WEND : VL_F_END,
                              (const uint8_t*)body.data(), body.size(), 180, out, sizeof out, lens, 200);
  size_t off = 0;
  for (size_t i = 0; i < nf; i++) {
    if (corrupt == 1 && i == 2) { off += lens[i]; continue; }                  // drop a chunk -> gap
    if (corrupt == 2 && i == 1) out[off + 5] ^= 0x40;                          // flip a payload bit -> crc
    if (corrupt == 3 && i == 2) { widgets ? L.rxWidgets(out + off, lens[i]) : L.rxData(out + off, lens[i]); }   // duplicate
    widgets ? L.rxWidgets(out + off, lens[i]) : L.rxData(out + off, lens[i]);
    off += lens[i];
  }
  for (int k = 0; k < 6; k++) { g_os_ms += 250; L.service(); }
}
static std::string snap_json(int rev, int ntasks) {
  std::string s = "{\"rev\":" + std::to_string(rev) + ",\"tasks\":[";
  for (int i = 0; i < ntasks; i++) {
    char b[160]; snprintf(b, sizeof b, "%s{\"id\":\"%d\",\"title\":\"Task number %d with a longish title\",\"date\":\"2026-12-%02d\",\"time\":\"%02d:30\",\"done\":%s}",
      i ? "," : "", 100 + i, i, 9 + i % 20, 8 + i % 10, i % 4 == 0 ? "true" : "false"); s += b;
  }
  s += "],\"alarms\":[{\"id\":\"7\",\"label\":\"Meds\",\"time\":\"08:00\",\"kind\":\"daily\",\"enabled\":true,\"next\":\"2026-12-09 08:00\"},"
       "{\"id\":\"8\",\"label\":\"Gym\",\"time\":\"18:00\",\"kind\":\"weekly\",\"enabled\":false,\"next\":\"\"}]}";
  return s;
}

int main() {
  // ───────────────────────────── crypto / util ─────────────────────────────
  SECTION("util");
  { uint8_t h[32]; os_sha256("abc", 3, h);
    CHECK(hex(h, 32) == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    os_sha256("", 0, h); CHECK(hex(h, 32) == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    CHECK(os_crc32("123456789", 9) == 0xCBF43926u);
    uint32_t a = os_crc32("1234", 4); CHECK(os_crc32("56789", 5, a) == 0xCBF43926u);            // chaining
    uint8_t m[32]; os_hmac_sha256((const uint8_t*)"key", 3, (const uint8_t*)"The quick brown fox jumps over the lazy dog", 43, m);
    CHECK(hex(m, 32) == "f7bc83f430538424b13298e6aa6fb143ef4d59a14946175997479dbc2d1a3cd8");
    uint8_t d[32]; os_pbkdf2_sha256((const uint8_t*)"password", 8, (const uint8_t*)"salt", 4, 1, d, 32);
    CHECK(hex(d, 32) == "120fb6cffcf8b32c43e7225256c4f837a86548c92ccc35480805987cb70be17b");
    os_pbkdf2_sha256((const uint8_t*)"password", 8, (const uint8_t*)"salt", 4, 4096, d, 32);
    CHECK(hex(d, 32) == "c5e478d59288c841aa530db6845c4c8d962893a001ce4e11a4963873aa98134a");
    char sm[4]; CHECK(!os_strlcpy(sm, 4, "abcdef") && !strcmp(sm, "abc")); }

  // ───────────────────────────── events ─────────────────────────────
  SECTION("events");
  { static int got = 0; static int ownerA = 0, ownerB = 0;
    auto fn = [](const OsEvent& e, void* c) { (*(int*)c) += e.a; };
    os_events_subscribe(fn, &ownerA); os_events_subscribe(fn, &ownerB, os_ev_bit(OS_EV_LINK_STATE));
    os_events_post(OS_EV_SNAPSHOT_COMMIT, 5); os_events_post(OS_EV_LINK_STATE, 2);
    CHECK(os_events_pump() == 2); CHECK(ownerA == 7); CHECK(ownerB == 2);                       // mask honoured
    os_events_unsubscribe_owner(&ownerA); os_events_post(OS_EV_LINK_STATE, 1); os_events_pump();
    CHECK(ownerA == 7 && ownerB == 3);                                                           // unsubscribed owner never called again
    for (int i = 0; i < 60; i++) os_events_post(OS_EV_HOUR_TICK);
    CHECK(os_events_dropped() > 0); os_events_pump(); os_events_unsubscribe_owner(&ownerB); (void)got;
    // handler that unsubscribes a later subscriber during dispatch
    static int X = 0, Y = 0; static int tokY;
    os_events_subscribe([](const OsEvent&, void* c) { X++; os_events_unsubscribe_owner(&Y); }, &X);
    tokY = os_events_subscribe([](const OsEvent&, void* c) { Y++; }, &Y);
    os_events_post(OS_EV_MINUTE_TICK); os_events_pump(); CHECK(X == 1 && Y == 0); (void)tokY;
    os_events_unsubscribe_owner(&X); CHECK(os_events_subscriber_count() == 0); }

  // ───────────────────────────── storage ─────────────────────────────
  SECTION("storage");
  { fresh_fs("st");
    CHECK(os_fs_write_atomic("a/b/c.txt", "hello", 5)); char b[16] = {0}; CHECK(os_fs_read("a/b/c.txt", b, 15) == 5 && !strcmp(b, "hello"));
    CHECK(os_fs_write_atomic("a/b/c.txt", "world!", 6)); CHECK(os_fs_read("a/b/c.txt", b, 15) == 6);
    CHECK(!os_fs_exists("a/b/c.txt.tmp"));                                                       // no torn temp left behind
    CHECK(!os_fs_write_atomic("../evil", "x", 1)); CHECK(os_fs_read("nope", b, 4) == -1);
    CHECK(os_fs_write_atomic("@sd/V/1.pcm", "pcm", 3)); char p[160]; os_fs_path(p, sizeof p, "@sd/V/1.pcm"); CHECK(strstr(p, "/sd/V/1.pcm") != nullptr);
    CHECK(os_kv_set_u32("ns", "k", 77) && os_kv_get_u32("ns", "k", 0) == 77); CHECK(!os_kv_set("bad ns", "k", "x", 1));
    CHECK(os_kv_get_u32("ns", "none", 9) == 9); }

  // ───────────────────────────── time ─────────────────────────────
  SECTION("time");
  { g_os_utc = 1796810400;                                    // 2026-12-09 10:00:00 UTC
    os_time_set_tz_minutes(330);
    OsLocal t = os_local_from_seconds(os_time_local_seconds());
    CHECK(t.year == 2026 && t.month == 12 && t.day == 9 && t.hour == 15 && t.minute == 30 && t.weekday == 3);   // Wed 15:30 IST
    int64_t s; CHECK(os_parse_local_datetime("2026-12-09 08:00", &s) && s == os_seconds_from_local(2026, 12, 9, 8, 0, 0));
    CHECK(os_parse_local_datetime("2026-12-09T08:00:30", &s)); CHECK(!os_parse_local_datetime("2026-13-09 08:00", &s));
    CHECK(!os_parse_local_datetime("2026-12-09 8:00", &s)); CHECK(!os_parse_local_datetime("junk", &s));
    char o[16]; os_format_hhmm(o, 16, 0, 5, true); CHECK(!strcmp(o, "12:05 AM")); os_format_hhmm(o, 16, 15, 30, false); CHECK(!strcmp(o, "15:30"));
    g_os_utc = 0; CHECK(!os_time_valid() && os_time_local_seconds() == 0); g_os_utc = 1796810400; }

  // ───────────────────────────── frames ─────────────────────────────
  SECTION("frames");
  { VlReassembler r(VL_F_DATA, VL_F_END, 4096); CHECK(r.init());
    std::string js(1000, 'x'); static uint8_t out[4096]; size_t lens[64];
    size_t nf = vl_build_stream(VL_F_DATA, VL_F_END, (const uint8_t*)js.data(), js.size(), 200, out, sizeof out, lens, 64);
    CHECK(nf == 6);
    auto run = [&](int mode) { size_t off = 0; VlResult last = VlResult::Pending;
      r.reset();
      for (size_t i = 0; i < nf; i++) {
        uint8_t tmp[300]; memcpy(tmp, out + off, lens[i]);
        if (mode == 1 && i == 2) { off += lens[i]; continue; }                // gap
        if (mode == 3 && i == 3) tmp[10] ^= 1;                                // crc
        if (mode == 2 && i == 2) r.feed(tmp, lens[i], 10);                    // duplicate chunk
        last = r.feed(tmp, lens[i], 10); off += lens[i];
        if (last == VlResult::Rejected) break;
      } return last; };
    CHECK(run(0) == VlResult::Complete && r.length() == 1000);
    CHECK(run(1) == VlResult::Rejected && r.lastReject() == VlReject::Gap);
    CHECK(run(2) == VlResult::Rejected && r.lastReject() == VlReject::Duplicate);
    CHECK(run(3) == VlResult::Rejected && r.lastReject() == VlReject::CrcMismatch);
    uint8_t stray[VL_END_LEN] = {VL_F_END, 1, 0, 1, 0}; r.reset(); CHECK(r.feed(stray, sizeof stray, 0) == VlResult::Rejected && r.lastReject() == VlReject::NoStart);
    { VlReassembler small(VL_F_DATA, VL_F_END, 100); small.init(); CHECK(small.feed(out, lens[0], 0) == VlResult::Pending);
      CHECK(small.tick(VL_STALL_MS + 1) == VlResult::Rejected && small.lastReject() == VlReject::TooLarge); }
    r.reset(); r.feed(out, lens[0], 100); CHECK(r.inProgress()); r.tick(100 + VL_STALL_MS + 1); CHECK(!r.inProgress() && r.lastReject() == VlReject::Stalled);
    uint8_t a[VL_ACK_LEN]; CHECK(vl_build_ack(a, sizeof a, true, 0x01020304, 5, 2) == 10 && a[0] == 0x81 && a[1] == 1 && a[2] == 4 && a[5] == 1 && a[6] == 5 && a[8] == 2);
    uint8_t va[6] = {0x82, 1, 0x34, 0x12, 0, 0}; bool ok; uint32_t id; CHECK(vl_parse_vack(va, 6, &ok, &id) && ok && id == 0x1234); }

  // ───────────────────────────── task mirror + link ─────────────────────────────
  SECTION("task mirror / link");
  { fresh_fs("link"); FakeT T; VentunoLink& L = ventunoLink; L.setAdvertising(true);
    CHECK(L.begin(&T, "7.0.0")); L.onConnected(); L.service();
    // a good snapshot commits, ACKs ok and survives a "reboot"
    push_stream(L, false, 1, snap_json(1, 12));
    CHECK(taskMirror.rev() == 1 && taskMirror.taskCount() == 12 && taskMirror.alarmCount() == 2);
    CHECK(!T.acks.empty() && T.acks.back()[1] == 1 && T.acks.back()[6] == 12);
    OsTask t0; taskMirror.taskAt(0, &t0); CHECK(!t0.done);                                           // sort: not-done first
    OsTask tl; taskMirror.taskAt(11, &tl); CHECK(tl.done);
    OsAlarmRec a0; taskMirror.alarmAt(0, &a0); CHECK(!strcmp(a0.id, "7") && a0.enabled && a0.nextLocal > 0);  // enabled first
    // corrupt streams: ACK ok=0, previous snapshot untouched (never partial)
    for (int mode = 1; mode <= 3; mode++) {
      size_t before = T.acks.size(); push_stream(L, false, 2, snap_json(2, 5), mode);
      CHECK(taskMirror.rev() == 1 && taskMirror.taskCount() == 12);
      CHECK(T.acks.size() > before && T.acks.back()[1] == 0);
    }
    // semantically invalid but well-framed snapshots are refused too
    const char* bad[] = {
      "{\"rev\":3,\"tasks\":[{\"id\":\"1\",\"title\":\"a\"},{\"id\":\"1\",\"title\":\"b\"}],\"alarms\":[]}",            // dup id
      "{\"rev\":3,\"tasks\":[{\"id\":1,\"title\":\"a\"}],\"alarms\":[]}",                                                  // id is not a string
      "{\"rev\":3,\"tasks\":[{\"id\":\"1\",\"title\":\"x\",\"date\":\"2026-02-31x\"}],\"alarms\":[]}",                    // bad date
      "{\"rev\":3,\"tasks\":[],\"alarms\":[{\"id\":\"1\",\"kind\":\"daily\",\"time\":\"8 am\"}]}",                         // bad time
      "{\"tasks\":[],\"alarms\":[]}", "not json at all", "{\"rev\":3,\"tasks\":{},\"alarms\":[]}"};
    for (const char* b : bad) { size_t n = T.acks.size(); push_stream(L, false, 3, b); CHECK(taskMirror.rev() == 1 && T.acks.size() > n && T.acks.back()[1] == 0); }
    // too many tasks
    { std::string big = snap_json(4, 33); push_stream(L, false, 4, big); CHECK(taskMirror.rev() == 1); }
    // restart: last-good loads from flash
    CHECK(taskMirror.loadFromFlash() && taskMirror.rev() == 1);
    // ops: optimistic toggle + queue + overlay after reboot
    OsTask first; taskMirror.taskAt(0, &first);
    char op[80];
    CHECK(L.setTaskDone(first.id, true));
    CHECK(T.ops.find("task.done") != std::string::npos && L.ops().count() == 1);                    // sent, kept until a snapshot shows it
    T.conn = false; CHECK(L.setTaskDone(first.id, false)); L.op("{\"op\":\"task.done\",\"id\":\"999\"}");
    CHECK(L.ops().count() == 2);
    L.setTaskDone(first.id, true); CHECK(L.ops().count() == 2);                                     // coalesces per item
    L.op("{\"op\":\"want\"}"); L.op("{\"op\":\"want\"}"); CHECK(L.ops().count() == 3);             // `want` is never doubled
    CHECK(!L.op("not json") && !L.op("{\"op\":\"x\"}"));
    T.ops.clear(); T.conn = true; L.onConnected(); for (int k = 0; k < 20; k++) { g_os_ms += 250; L.service(); }
    CHECK(L.pendingChanges() == 2 && T.ops.find("widget.refresh") != std::string::npos && T.ops.find("\"id\":\"999\"") != std::string::npos);
    // overlay on boot: unconfirmed ops are reapplied over the stored snapshot
    T.conn = false; CHECK(L.setTaskDone(first.id, false));
    taskMirror.setTaskDone(first.id, true); taskMirror.loadFromFlash();
    { OpsQueue q; q.load(); for (int i = 0; i < q.count(); i++) taskMirror.applyOpLine(q.at(i)); }
    { OsTask chk; CHECK(taskMirror.findTask(first.id, &chk) && !chk.done); (void)op; }
    // disconnect mid-transfer must discard the partial stream
    T.conn = true;
    { static uint8_t out[8192]; size_t lens[100]; std::string js = snap_json(9, 10);
      size_t nf = vl_build_stream(VL_F_DATA, VL_F_END, (const uint8_t*)js.data(), js.size(), 180, out, sizeof out, lens, 100); size_t off = 0;
      for (size_t i = 0; i + 1 < nf; i++) { L.rxData(out + off, lens[i]); off += lens[i]; } L.service();
      L.onDisconnected(); L.service(); L.onConnected(); L.service();
      L.rxData(out + off, lens[nf - 1]); L.service(); CHECK(taskMirror.rev() == 1); }                // the END alone is "no-start"
    // RX ring overflow (flood from the BLE task) fails safe
    { uint8_t junk[10] = {2, 0, 0, 1, 2, 3, 4, 5, 6, 7}; for (int i = 0; i < 200; i++) L.rxData(junk, 10); CHECK(L.statRxDropped() > 0); for (int k = 0; k < 20; k++) L.service(); CHECK(taskMirror.rev() == 1); }
    char info[200]; L.infoJson(info, sizeof info); CHECK(strstr(info, "\"fw\":\"7.0.0\"") && strstr(info, "\"rev\":1")); }

  // ───────────────────────────── widgets ─────────────────────────────
  SECTION("widgets");
  { WidgetStore& W = widgetStore; char why[24];
    const char* good = "{\"rev\":3,\"clock\":\"2026-12-09 15:30\",\"weather\":{\"ok\":true,\"city\":\"Bengaluru\",\"temp_c\":24.5,\"humidity\":60,\"wind_kmh\":9,\"condition\":\"Clear\",\"at\":\"2026-12-09 15:00\"},"
      "\"next\":{\"title\":\"Standup\",\"time\":\"16:00\",\"date\":\"2026-12-09\"},\"focus\":{\"events\":4,\"off_task\":1,\"focus_pct\":82},\"counts\":{\"tasks\":6,\"done\":2}}";
    CHECK(W.commit(good, strlen(good), why, sizeof why));
    int64_t now = os_time_local_seconds();
    CHECK(W.weatherState(now) == OsWeatherState::Fresh);
    CHECK(W.weatherState(now + OS_CFG_WEATHER_TTL_S + 3600) == OsWeatherState::Stale);               // a day offline => never "current"
    CHECK(W.weatherState(now - 7200) == OsWeatherState::Stale);                                      // "at" in the future: distrust
    OsWidgets w = W.get(); CHECK(w.next.have && !strcmp(w.next.title, "Standup") && w.focus.focusPct == 82 && w.counts.tasks == 6);
    const char* notok = "{\"rev\":4,\"weather\":{\"ok\":false}}"; CHECK(W.commit(notok, strlen(notok), why, sizeof why) && W.weatherState(now) == OsWeatherState::Unavailable);
    const char* half = "{\"rev\":5,\"weather\":{\"ok\":true,\"city\":\"X\"}}"; CHECK(W.commit(half, strlen(half), why, sizeof why) && W.weatherState(now) == OsWeatherState::Unavailable);
    const char* absurd = "{\"rev\":6,\"weather\":{\"ok\":true,\"city\":\"X\",\"temp_c\":500,\"condition\":\"x\",\"at\":\"2026-12-09 15:00\"}}"; W.commit(absurd, strlen(absurd), why, sizeof why);
    CHECK(W.weatherState(now) == OsWeatherState::Unavailable);
    CHECK(!W.commit("{\"weather\":{}}", 14, why, sizeof why)); CHECK(W.commit("{\"rev\":7,\"focus\":{\"focus_pct\":140}}", 36, why, sizeof why) && !W.get().focus.have);     // bad card dropped, not the push
    W.commit(good, strlen(good), why, sizeof why); CHECK(W.loadFromFlash() && W.get().rev == 3);
    // through the link (framed)
    FakeT T; VentunoLink& L = ventunoLink; L.begin(&T, "7"); push_stream(L, true, 8, std::string(good).replace(7, 1, "8")); CHECK(widgetStore.get().rev == 8);
    size_t n = T.acks.size(); push_stream(L, true, 9, good, 2); CHECK(widgetStore.get().rev == 8); (void)n; }

  // ───────────────────────────── alarm engine ─────────────────────────────
  SECTION("alarms");
  { fresh_fs("al"); taskMirror.commit(snap_json(1, 2).c_str(), snap_json(1, 2).size(), nullptr, 0); alarmEngine.load();
    OsAlarmDecision d[4]; int64_t t0; os_parse_local_datetime("2026-12-09 08:00", &t0);
    CHECK(alarmEngine.poll(t0 - 1, d, 4) == 0);                                                      // not yet
    CHECK(alarmEngine.poll(t0, d, 4) == 1 && !strcmp(d[0].key, "7") && !d[0].missed && d[0].repeat == OsRepeat::Daily);
    CHECK(alarmEngine.poll(t0 + 1, d, 4) == 0 && alarmEngine.poll(t0 + 3600, d, 4) == 0);            // board away: NEVER re-rings
    alarmEngine.load(); CHECK(alarmEngine.poll(t0 + 5, d, 4) == 0);                                  // ... and not after a reboot either
    // board resync moves next forward -> a new pair, rings tomorrow
    std::string s2 = snap_json(2, 2); size_t p = s2.find("2026-12-09 08:00"); s2.replace(p, 16, "2026-12-10 08:00");
    taskMirror.commit(s2.c_str(), s2.size(), nullptr, 0); alarmEngine.prune();
    CHECK(alarmEngine.firedCount() == 0); int64_t t1 = t0 + 86400;
    CHECK(alarmEngine.poll(t1 + 20 * 60, d, 4) == 1 && d[0].missed);                                 // 20 min late: reported as missed
    CHECK(alarmEngine.poll(0, d, 4) == 0);                                                           // RTC unset: silent
    taskMirror.setAlarmEnabled("7", false); alarmEngine.prune(); s2 = snap_json(3, 2); (void)s2; }

  // ───────────────────────────── security ─────────────────────────────
  SECTION("security");
  { fresh_fs("sec"); OsSecurity& S = osSecurity; S.wipeForTest(); CHECK(!S.begin() && !S.pinSet());
    CHECK(S.verify("123456").status == OsPinStatus::NotSet);
    CHECK(S.setInitialPin("12345") == OsPinStatus::BadFormat && S.setInitialPin("12a456") == OsPinStatus::BadFormat);
    CHECK(S.setInitialPin("482915") == OsPinStatus::Ok && S.pinSet());
    { OsPinResult r = S.verify("000000"); CHECK(r.status == OsPinStatus::Wrong && r.fails == 1); }
    CHECK(S.verify("48291").status == OsPinStatus::BadFormat);
    // 4 more wrong -> 5th failure triggers the 30 s lockout
    for (int i = 0; i < 3; i++) S.verify("111111");
    OsPinResult r5 = S.verify("222222"); CHECK(r5.status == OsPinStatus::Wrong && r5.lockMs == 30000);
    CHECK(S.verify("482915").status == OsPinStatus::Locked);                                          // correct PIN refused while locked
    // reboot while locked (RTC valid): lockout survives, deadline is absolute
    g_os_ms += 10000; g_os_utc += 10; S.begin(); CHECK(S.lockoutRemainingMs() > 15000 && S.lockoutRemainingMs() <= 20000 && S.failCount() == 5);
    CHECK(S.verify("482915").status == OsPinStatus::Locked);
    // reboot with RTC unusable: full penalty again, can't be shortened by power cycling
    { int64_t keep = g_os_utc; g_os_utc = 0; S.begin(); CHECK(S.lockoutRemainingMs() >= 29000); g_os_utc = keep; }
    g_os_ms += 31000; g_os_utc += 31; S.begin(); CHECK(S.lockoutRemainingMs() == 0);
    OsPinResult ok = S.verify("482915"); CHECK(ok.status == OsPinStatus::Ok && S.failCount() == 0);
    // counter persists BEFORE compare: simulate pulling power during verification by reloading right after a wrong try
    S.verify("999999"); S.begin(); CHECK(S.failCount() == 1);
    CHECK(OsSecurity::penaltySeconds(4) == 0 && OsSecurity::penaltySeconds(5) == 30 && OsSecurity::penaltySeconds(9) == 3600 && OsSecurity::penaltySeconds(20) == 86400);
    CHECK(S.changePin("000000", "135790") == OsPinStatus::Wrong); CHECK(S.changePin("482915", "135790") == OsPinStatus::Ok);
    CHECK(S.verify("482915").status == OsPinStatus::Wrong); CHECK(S.verify("135790").status == OsPinStatus::Ok);
    // stored record never contains the PIN
    { char raw[200]; int n = os_kv_get("osdev", "pin", raw, sizeof raw); bool leak = false; for (int i = 0; i + 6 <= n; i++) if (!memcmp(raw + i, "135790", 6)) leak = true; CHECK(n > 0 && !leak); }
    // unlock chain
    struct FV : OsVoiceEngine { int res = 0; bool av = true; bool started = false;
      bool available() override { return av; } void startListening(uint32_t) override { started = true; }
      int poll() override { return res; } void stop() override { started = false; } } fv;
    OsUnlockChain C; C.setVoiceEngine(&fv); S.lockNow(); C.begin();
    CHECK(C.step() == OsUnlockStep::Pin && !fv.started);                                            // PIN first; voice off by default
    CHECK(C.submitPin("000000").status == OsPinStatus::Wrong && !S.unlocked());
    CHECK(C.submitPin("135790").status == OsPinStatus::Ok && S.unlocked() && C.step() == OsUnlockStep::Done);
    S.lockNow(); CHECK(!S.unlocked()); OsUnlockChain C2; CHECK(C2.submitPin("135790").status == OsPinStatus::BadFormat);   // PIN before gesture is ignored
    os_events_pump(); }

  // ───────────────────────────── voice notes ─────────────────────────────
  SECTION("voice notes");
  { fresh_fs("vn"); FakeT T; VentunoLink& L = ventunoLink; L.begin(&T, "7");
    struct Mic : MicSource { int left = 0; bool on = false; int16_t v = 12000; bool start() override { on = true; return true; }
      int read(int16_t* o, int mx) override { int n = left < mx ? left : mx; for (int i = 0; i < n; i++) o[i] = (int16_t)(v * ((i & 8) ? 1 : -1)); left -= n; return n; }
      void stop() override { on = false; } } mic;
    VoiceNotes& V = voiceNotes; V.begin(&L, &mic);
    // too-short recording is discarded
    mic.left = 1000; CHECK(V.startRecording()); V.service(); V.stopRecording(); CHECK(V.noteCount() == 0 && V.state() == OsVoiceState::Idle);
    // 3 s note
    mic.left = OS_VOICE_RATE * 3; CHECK(V.startRecording() && V.state() == OsVoiceState::Recording);
    for (int i = 0; i < 400 && mic.left > 0; i++) V.service(); CHECK(V.level() > 20 && V.recordSeconds() >= 2);
    for (int i = 0; i < 3; i++) V.service(); V.stopRecording();
    CHECK(V.noteCount() == 1); OsVoiceNote n0; V.noteAt(0, &n0); CHECK(n0.status == OsNoteStatus::Staged && n0.seconds == 3 && n0.bytes >= 3 * OS_VOICE_BYTES_PER_SEC && n0.name[0]);
    // upload with a congested radio (every 3rd frame refused): the stream must still be exact
    T.voiceBusyEvery = 3; T.conn = true;
    for (int i = 0; i < 4000; i++) { V.service(); g_os_ms += 5; if (!T.voice.empty() && T.voice.back()[0] == VL_OP_VEND) break; }
    CHECK(!T.voice.empty() && T.voice.back()[0] == VL_OP_VEND && V.state() == OsVoiceState::Uploading);
    // verify what the board would see
    { auto le16 = [](const uint8_t* p) { return (uint32_t)(p[0] | (p[1] << 8)); };
      auto le32 = [](const uint8_t* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24); };
      size_t i = 0; auto& st = T.voice[i]; CHECK(st[0] == VL_OP_VSTART && st.size() == 16 && le32(&st[1]) == n0.id && le32(&st[5]) == 16000 && st[9] == VL_VOICE_ENC_MP3);
      uint32_t count = le16(&st[10]), vcrc = le32(&st[12]); i++;
      uint32_t crc = 0, seq = 0, bytes = 0; for (; i + 1 < T.voice.size(); i++) { auto& f = T.voice[i]; CHECK(f[0] == VL_OP_VCHUNK && le32(&f[1]) == n0.id);
        CHECK(le16(&f[5]) == seq); seq++; crc = os_crc32(f.data() + 7, f.size() - 7, crc); bytes += (uint32_t)f.size() - 7; }
      auto& e = T.voice.back(); CHECK(e[0] == VL_OP_VEND && e.size() == 15 && le32(&e[1]) == n0.id && le16(&e[5]) == seq && le32(&e[7]) == crc && le32(&e[11]) == bytes);
      CHECK(count == seq && vcrc == crc && bytes == n0.bytes); }
    // VACK ok -> note Acked, staged file freed
    { uint8_t ack[6] = {VL_OP_VACK, 1, (uint8_t)n0.id, 0, 0, 0}; L.rxVoiceCtl(ack, 6); L.service(); V.service(); V.noteAt(0, &n0);
      CHECK(n0.status == OsNoteStatus::Acked); char p[96]; snprintf(p, sizeof p, "@mp3/VNOTES/%s", n0.name); CHECK(os_fs_exists(p)); }
    // second note: VACK never arrives -> one retry with a NEW id, then Failed
    mic.left = OS_VOICE_RATE * 2; T.voice.clear(); T.voiceBusyEvery = 0; V.startRecording(); for (int i = 0; i < 400 && mic.left > 0; i++) V.service(); V.service(); V.stopRecording();
    OsVoiceNote n1; V.noteAt(0, &n1); CHECK(n1.id != n0.id);
    int starts = 0;
    for (int i = 0; i < 20000 && V.state() != OsVoiceState::Failed; i++) { V.service(); g_os_ms += 5; }
    uint32_t ids[2] = {0, 0}; for (auto& f : T.voice) if (f[0] == VL_OP_VSTART) { if (starts < 2) ids[starts] = f[1] | (f[2] << 8); starts++; }
    CHECK(ids[0] == n1.id && ids[1] != ids[0]);
    CHECK(starts == 2); V.noteAt(0, &n1); CHECK(n1.status == OsNoteStatus::Failed && V.state() == OsVoiceState::Failed);
    // reboot: staged/interrupted notes resume
    V.begin(&L, &mic); CHECK(V.noteCount() == 2);
    // delete an acked note queues voice.delete for the board
    T.ops.clear(); CHECK(V.deleteNote(n0.id) && V.noteCount() == 1); CHECK(T.ops.find("voice.delete") != std::string::npos);
    // link drop mid-upload restarts the stream from VSTART on reconnect
    mic.left = OS_VOICE_RATE * 2; V.startRecording(); for (int i = 0; i < 400 && mic.left > 0; i++) V.service(); V.service(); V.stopRecording();
    T.voice.clear(); T.voiceBusyEvery = 0; for (int i = 0; i < 20; i++) V.service(); size_t mid = T.voice.size(); CHECK(mid >= 1);
    T.conn = false; V.service(); T.conn = true; T.voice.clear(); for (int i = 0; i < 20; i++) V.service(); CHECK(!T.voice.empty() && T.voice[0][0] == VL_OP_VSTART); }

  printf("\n%d passed, %d failed\n", g_pass, g_fail);
  return g_fail ? 1 : 0;
}
