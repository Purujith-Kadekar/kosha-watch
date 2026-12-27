#include "os/game2048.h"
#include "os/stopwatch.h"
#include "os/face_pack.h"
#include "os/face_data.h"
#include <glob.h>
#include <stdio.h>
#include <string.h>
#include <string>
static int pass = 0, fail = 0;
#define CHECK(c) do { if (c) pass++; else { fail++; printf("  FAIL line %d: %s\n", __LINE__, #c); } } while (0)


static void put(Game2048& g, const int e[16]) { g.clear(); for (int i = 0; i < 16; i++) g.setCell(i / 4, i % 4, (uint8_t)e[i]); }
static void row(Game2048& g, int r, uint8_t a, uint8_t b, uint8_t c, uint8_t d) { g.setCell(r, 0, a); g.setCell(r, 1, b); g.setCell(r, 2, c); g.setCell(r, 3, d); }

int main() {
  { Game2048 g; g.reset(7); int tiles = 0; for (int r = 0; r < 4; r++) for (int c = 0; c < 4; c++) tiles += g.cell(r, c) != 0; CHECK(tiles == 2);
    g.clear();
    row(g, 0, 1, 1, 1, 1); CHECK(g.move(G2Dir::Left));
    CHECK(g.cell(0, 0) == 2 && g.cell(0, 1) == 2 && g.cell(0, 2) == 0 && g.cell(0, 3) == 0); CHECK(g.score() == 8);   // 4+4
    g.clear(); row(g, 1, 2, 1, 1, 0); g.move(G2Dir::Left); CHECK(g.cell(1, 0) == 2 && g.cell(1, 1) == 2);   // [4,2,2,_] -> [4,4,_,_]
    g.clear(); row(g, 2, 1, 1, 2, 2); g.move(G2Dir::Right); CHECK(g.cell(2, 3) == 3 && g.cell(2, 2) == 2);   // [2,2,4,4] -> [_,_,4,8]
    g.clear(); g.setCell(0, 0, 3); g.setCell(1, 0, 3); g.move(G2Dir::Up); CHECK(g.cell(0, 0) == 4);
    g.clear(); g.setCell(0, 0, 3); g.setCell(3, 0, 3); g.move(G2Dir::Down); CHECK(g.cell(3, 0) == 4);
    // no-op move spawns nothing
    g.clear(); g.setCell(0, 0, 5); uint32_t s = g.score(); CHECK(!g.move(G2Dir::Left) && !g.move(G2Dir::Up) && g.score() == s);
    int tcount = 0; for (int r = 0; r < 4; r++) for (int c = 0; c < 4; c++) tcount += g.cell(r, c) != 0; CHECK(tcount == 1);
    // a merge happens once per tile per move
    g.clear(); row(g, 0, 1, 1, 2, 0); g.move(G2Dir::Left); CHECK(g.cell(0, 0) == 2 && g.cell(0, 1) == 2);
    // game over: full checkerboard with no equal neighbours
    int cb[16] = {1,2,1,2, 2,1,2,1, 1,2,1,2, 2,1,2,1}; put(g, cb); CHECK(g.over());
    int nb[16] = {1,2,1,2, 2,1,2,1, 1,2,1,2, 2,1,2,2}; put(g, nb); CHECK(!g.over());
    g.clear(); g.setCell(0, 0, 10); g.setCell(0, 1, 10); g.move(G2Dir::Left); CHECK(g.won());
    // best score follows
    CHECK(g.best() >= g.score()); }
  { Stopwatch s; s.start(1000); CHECK(s.elapsed(1500) == 500); s.lap(1500); s.stop(2000); CHECK(s.elapsed(9999) == 1000 && !s.running());
    s.start(5000); CHECK(s.elapsed(5250) == 1250); s.lap(5250); CHECK(s.laps() == 2 && s.lapAt(0) == 500 && s.lapAt(1) == 750); s.reset(); CHECK(s.elapsed(0) == 0);
    Stopwatch w; w.start(0xFFFFFF00u); CHECK(w.elapsed(0x100u) == 0x200u);                                   // survives millis() wrap
    CountdownTimer t; t.set(10000); t.start(100); CHECK(t.remaining(4100) == 6000 && !t.takeFired(4100)); t.pause(4100); CHECK(t.remaining(99999) == 6000);
    t.start(200000); CHECK(t.takeFired(206000) && !t.takeFired(207000) && t.remaining(207000) == 0); t.reset(); CHECK(t.remaining(0) == 10000); }
  { FaceDef f; char why[32];
    const char* good = "{\"name\":\"T\",\"bg\":\"#000010\",\"elements\":["
      "{\"type\":\"ticks\",\"x\":205,\"y\":251,\"radius\":201},{\"type\":\"numerals\",\"x\":205,\"y\":251,\"radius\":146,\"size\":4},{\"type\":\"hands\",\"x\":205,\"y\":251,\"radius\":201,\"color2\":\"#FF9F0A\"},"
      "{\"type\":\"circle\",\"x\":16,\"y\":16,\"w\":80,\"color\":\"#34C759\",\"icon\":\"tasks\",\"isz\":42,\"badge\":\"tasks_todo\",\"tap\":\"tasks\"},"
      "{\"type\":\"card\",\"x\":18,\"y\":168,\"w\":118,\"h\":128,\"icon\":\"alarm\",\"value\":\"alarm_next\",\"label\":\"ALARM\"},"
      "{\"type\":\"rings\",\"x\":205,\"y\":225,\"radius\":172,\"w\":24,\"rings\":[{\"src\":\"focus\",\"color\":\"#FF375F\"},{\"src\":\"battery\"}]},"
      "{\"type\":\"label\",\"text\":\"hi\",\"x\":10,\"y\":10}]}";
    CHECK(face_parse(good, strlen(good), &f, why, sizeof why) && f.count == 7 && f.bg == 0x000010);
    CHECK(f.el[3].kind == FaceEl::Circle && f.el[3].h == 80 && f.el[3].badge == FaceSrc::TasksTodo && !strcmp(f.el[3].tap, "tasks") && f.el[3].isz == 42);
    CHECK(f.el[5].kind == FaceEl::Rings && f.el[5].nrings == 2 && f.el[5].ring[0].src == FaceSrc::Focus && f.el[5].ring[0].color == 0xFF375F && f.el[5].ring[1].color == 0xFFFFFF);
    const char* bad[] = {"{}", "garbage", "{\"name\":\"x\",\"elements\":[]}", "{\"name\":\"a/b\",\"elements\":[{\"type\":\"time\"}]}",
      "{\"name\":\"x\",\"elements\":[{\"type\":\"rm -rf\"}]}", "{\"name\":\"x\",\"elements\":[{\"type\":\"time\",\"x\":9999}]}",
      "{\"name\":\"x\",\"elements\":[{\"type\":\"time\",\"color\":\"red\"}]}", "{\"name\":\"x\",\"elements\":[{\"type\":\"time\",\"size\":9}]}",
      "{\"name\":\"x\",\"elements\":[{\"type\":\"time\",\"align\":\"up\"}]}", "{\"name\":\"x\",\"elements\":[{\"type\":\"hands\",\"radius\":9000}]}",
      "{\"name\":\"x\",\"elements\":[{\"type\":\"label\"}]}",
      "{\"name\":\"x\",\"elements\":[{\"type\":\"circle\",\"w\":80}]}",                                         // circle without an icon
      "{\"name\":\"x\",\"elements\":[{\"type\":\"circle\",\"w\":80,\"icon\":\"rocket\"}]}",                   // unknown icon
      "{\"name\":\"x\",\"elements\":[{\"type\":\"circle\",\"w\":80,\"icon\":\"tasks\",\"badge\":\"nope\"}]}",   // unknown data source
      "{\"name\":\"x\",\"elements\":[{\"type\":\"circle\",\"w\":80,\"icon\":\"tasks\",\"tap\":\"rm\"}]}",      // unknown app
      "{\"name\":\"x\",\"elements\":[{\"type\":\"card\",\"w\":10,\"h\":10}]}",                                    // too small
      "{\"name\":\"x\",\"elements\":[{\"type\":\"rings\"}]}", "{\"name\":\"x\",\"elements\":[{\"type\":\"rings\",\"w\":99,\"rings\":[{\"src\":\"focus\"}]}]}",
      "{\"name\":\"x\",\"elements\":[{\"type\":\"rings\",\"rings\":[{\"src\":\"a\"},{\"src\":\"b\"}]}]}",
      "{\"name\":\"x\",\"elements\":[{\"type\":\"isz\"}]}", "{\"name\":\"x\",\"elements\":[{\"type\":\"pill\",\"w\":100,\"h\":60,\"isz\":500}]}"};
    for (const char* b : bad) { FaceDef keep; memset(&keep, 0x5a, sizeof keep); FaceDef copy = keep; CHECK(!face_parse(b, strlen(b), &keep, why, sizeof why) && !memcmp(&keep, &copy, sizeof keep)); }
    std::string many = "{\"name\":\"m\",\"elements\":["; for (int i = 0; i < FACE_MAX_EL + 1; i++) many += std::string(i ? "," : "") + "{\"type\":\"date\"}"; many += "]}";
    CHECK(!face_parse(many.c_str(), many.size(), &f, why, sizeof why));
    std::string huge(FACE_MAX_JSON + 1, ' '); CHECK(!face_parse(huge.c_str(), huge.size(), &f, why, sizeof why));
    // every shipped face (built-in assets + SD templates) must validate with the real parser
    glob_t g; int shipped = 0;
    for (const char* pat : {"../../assets/faces/*.json", "../../sdcard_template/FACES/*/face.json"}) {
      if (glob(pat, 0, nullptr, &g) == 0) { for (size_t i = 0; i < g.gl_pathc; i++) { FILE* fp = fopen(g.gl_pathv[i], "rb"); static char buf[8192]; size_t n = fread(buf, 1, sizeof buf, fp); fclose(fp);
        bool ok = face_parse(buf, n, &f, why, sizeof why); if (!ok) printf("  shipped face rejected: %s (%s)\n", g.gl_pathv[i], why); CHECK(ok); shipped++; } globfree(&g); } }
    CHECK(shipped >= 5);
    CHECK(face_builtin_count() == 3 && !strcmp(face_builtin(0).name, "Classic Analog") && !strcmp(face_builtin(1).name, "Modular") && !strcmp(face_builtin(2).name, "Rings"));
    for (int i = 0; i < 3; i++) CHECK(face_builtin(i).count >= 7);
    { bool gear = false; for (int i = 0; i < face_builtin(0).count; i++) { const FaceElement& e = face_builtin(0).el[i]; if (!strcmp(e.icon, "gear") && !strcmp(e.tap, "settings")) gear = true; }
      CHECK(gear);                                                                            // the settings button is a GEAR
      for (int k = 0; k < 3; k++) for (int i = 0; i < face_builtin(k).count; i++) { const FaceElement& e = face_builtin(k).el[i]; if (!strcmp(e.icon, "bt")) CHECK(e.tap[0] == 0); } }   // a Bluetooth icon is status only, never a button
    CHECK(face_builtin(0).el[0].kind == FaceEl::Ticks && face_builtin(2).el[1].kind == FaceEl::Rings && face_builtin(2).el[1].nrings == 3);
    // source-name table round-trips
    for (int s = 1; s <= (int)FaceSrc::Seconds; s++) { bool ok; FaceSrc r = face_src_from_name(face_src_name((FaceSrc)s), &ok); CHECK(ok && r == (FaceSrc)s); }
  }
  { // face_data: what the complications show
    FaceData d; char b[64];
    d.synced = true; d.todo = 4; d.totalN = 5; d.doneN = 1; d.haveAlarm = true; strcpy(d.alarm, "08:30"); d.weatherFresh = true; d.tempC = 22; strcpy(d.cond, "Partly cloudy");
    d.link = OsLinkState::Idle; d.battery = 72; d.haveFocus = true; d.focus = 84; d.timerMs = 300000; d.notesUnsent = 2; d.second = 30;
    d.haveNext = true; strcpy(d.nextTitle, "Pay bill"); strcpy(d.nextTime, "17:00"); d.haveNote = true; strcpy(d.lastNote, "Voice note sent");
    CHECK(!strcmp(face_src_text(FaceSrc::TasksTodo, d, b, sizeof b), "4") && !strcmp(face_src_text(FaceSrc::AlarmNext, d, b, sizeof b), "08:30"));
    CHECK(!strcmp(face_src_text(FaceSrc::Weather, d, b, sizeof b), "22\xC2\xB0") && !strcmp(face_src_text(FaceSrc::WeatherCond, d, b, sizeof b), "PARTLY"));
    CHECK(!strcmp(face_src_text(FaceSrc::Link, d, b, sizeof b), "Connected") && !strcmp(face_src_text(FaceSrc::Battery, d, b, sizeof b), "72%") && !strcmp(face_src_text(FaceSrc::Timer, d, b, sizeof b), "5:00"));
    CHECK(face_src_count(FaceSrc::TasksTodo, d) == 4 && face_src_count(FaceSrc::NotesUnsent, d) == 2 && face_src_count(FaceSrc::Battery, d) == -1);
    CHECK(face_src_pct(FaceSrc::Focus, d) == 84 && face_src_pct(FaceSrc::TasksDone, d) == 20 && face_src_pct(FaceSrc::Battery, d) == 72 && face_src_pct(FaceSrc::Seconds, d) == 50);
    CHECK(face_src_dot(FaceSrc::Link, d) == 1); d.link = OsLinkState::Syncing; CHECK(face_src_dot(FaceSrc::Link, d) == 2); d.link = OsLinkState::Off; CHECK(face_src_dot(FaceSrc::Link, d) == 0);
    // PRIVACY: locked => no task title, no note text, no next-time
    d.unlocked = false;
    CHECK(!strcmp(face_src_text(FaceSrc::NextTask, d, b, sizeof b), "Locked") && !strcmp(face_src_text(FaceSrc::LastNote, d, b, sizeof b), "New activity") && face_src_text(FaceSrc::NextTime, d, b, sizeof b)[0] == 0);
    d.unlocked = true;
    CHECK(!strcmp(face_src_text(FaceSrc::NextTask, d, b, sizeof b), "Pay bill") && !strcmp(face_src_text(FaceSrc::NextTime, d, b, sizeof b), "17:00") && !strcmp(face_src_text(FaceSrc::LastNote, d, b, sizeof b), "Voice note sent"));
    // unknown / stale data is never shown as a value
    d.weatherFresh = false; CHECK(!strcmp(face_src_text(FaceSrc::Weather, d, b, sizeof b), "--") && !strcmp(face_src_text(FaceSrc::WeatherCond, d, b, sizeof b), "WEATHER"));
    d.synced = false; CHECK(!strcmp(face_src_text(FaceSrc::TasksTodo, d, b, sizeof b), "--") && face_src_count(FaceSrc::TasksTodo, d) == -1);
    d.haveAlarm = false; CHECK(!strcmp(face_src_text(FaceSrc::AlarmNext, d, b, sizeof b), "--")); d.haveFocus = false; CHECK(face_src_pct(FaceSrc::Focus, d) == -1);
    d.totalN = 0; CHECK(face_src_pct(FaceSrc::TasksDone, d) == -1);
    d.timerMs = 61000; face_fmt_mmss(b, sizeof b, d.timerMs); CHECK(!strcmp(b, "1:01"));
  }
  printf("%d passed, %d failed\n", pass, fail); return fail != 0;
}
