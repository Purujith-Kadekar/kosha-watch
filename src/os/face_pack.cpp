#include "os/face_pack.h"
#include "os/os_icon_names.h"
#include "os/os_util.h"
#include <ArduinoJson.h>
#include <string.h>

static bool parse_color(const char* s, uint32_t* out) {
  if (!s || s[0] != '#' || strlen(s) != 7) return false;
  uint32_t v = 0;
  for (int i = 1; i < 7; i++) { char c = s[i]; int d = (c >= '0' && c <= '9') ? c - '0' : (c >= 'a' && c <= 'f') ? c - 'a' + 10 : (c >= 'A' && c <= 'F') ? c - 'A' + 10 : -1; if (d < 0) return false; v = v * 16 + d; }
  *out = v; return true;
}
static const struct { const char* n; FaceEl k; } KINDS[] = {
  {"time", FaceEl::Time}, {"date", FaceEl::Date}, {"seconds", FaceEl::Seconds}, {"battery", FaceEl::Battery}, {"next_task", FaceEl::NextTask},
  {"weather", FaceEl::Weather}, {"label", FaceEl::Label}, {"ticks", FaceEl::Ticks}, {"numerals", FaceEl::Numerals}, {"hands", FaceEl::Hands},
  {"analog", FaceEl::Hands}, {"date_window", FaceEl::DateWindow}, {"circle", FaceEl::Circle}, {"card", FaceEl::Card}, {"pill", FaceEl::Pill},
  {"chip", FaceEl::Chip}, {"row_next", FaceEl::RowNext}, {"row_note", FaceEl::RowNote}, {"rings", FaceEl::Rings}, {"link", FaceEl::Link}};
static const struct { const char* n; FaceSrc s; } SRCS[] = {
  {"tasks_todo", FaceSrc::TasksTodo}, {"alarm_next", FaceSrc::AlarmNext}, {"weather", FaceSrc::Weather}, {"weather_cond", FaceSrc::WeatherCond},
  {"link", FaceSrc::Link}, {"battery", FaceSrc::Battery}, {"focus", FaceSrc::Focus}, {"tasks_done", FaceSrc::TasksDone}, {"timer", FaceSrc::Timer},
  {"notes_unsent", FaceSrc::NotesUnsent}, {"next_task", FaceSrc::NextTask}, {"next_time", FaceSrc::NextTime}, {"last_note", FaceSrc::LastNote}, {"seconds", FaceSrc::Seconds}};
static const char* const TAPS[] = {"tasks", "notes", "clock", "2048", "settings", "vault", nullptr};

bool face_icon_valid(const char* n) { for (int i = 0; OS_ICON_NAMES[i]; i++) if (!strcmp(OS_ICON_NAMES[i], n)) return true; return false; }
bool face_tap_valid(const char* a) { for (int i = 0; TAPS[i]; i++) if (!strcmp(TAPS[i], a)) return true; return false; }
FaceSrc face_src_from_name(const char* n, bool* ok) {
  for (auto& s : SRCS) if (!strcmp(s.n, n)) { if (ok) *ok = true; return s.s; }
  if (ok) *ok = false; return FaceSrc::None;
}
const char* face_src_name(FaceSrc v) { for (auto& s : SRCS) if (s.s == v) return s.n; return "none"; }

static bool read_src(JsonObject& e, const char* key, FaceSrc* out) {
  if (!e[key].is<const char*>()) { *out = FaceSrc::None; return true; }
  bool ok; *out = face_src_from_name(e[key], &ok); return ok;
}
static bool safe_text(const char* t, size_t maxLen) {
  if (!t[0] || strlen(t) > maxLen) return false;
  for (const char* c = t; *c; c++) if ((unsigned char)*c < 32) return false;
  return true;
}

bool face_parse(const char* json, size_t len, FaceDef* out, char* why, size_t cap) {
  auto bad = [&](const char* m) { if (why) os_strlcpy(why, cap, m); return false; };
  if (len == 0 || len > FACE_MAX_JSON) return bad("size");
  JsonDocument d;
  if (deserializeJson(d, json, len)) return bad("json");
  FaceDef* f = new FaceDef(); memset(f, 0, sizeof *f);
  struct Guard { FaceDef* p; ~Guard() { delete p; } } g{f};
  const char* nm = d["name"] | "";
  if (!nm[0] || strlen(nm) >= sizeof f->name) return bad("name");
  for (const char* c = nm; *c; c++) if ((unsigned char)*c < 32 || *c == '/' || *c == '\\') return bad("name chars");
  os_strlcpy(f->name, sizeof f->name, nm);
  f->bg = 0x000000;
  if (d["bg"].is<const char*>() && !parse_color(d["bg"], &f->bg)) return bad("bg");
  f->aod = d["aod"] | true;
  JsonArray a = d["elements"].as<JsonArray>();
  if (a.isNull() || a.size() == 0) return bad("elements");
  if (a.size() > FACE_MAX_EL) return bad("too many elements");
  for (JsonObject e : a) {
    FaceElement& x = f->el[f->count];
    memset(&x, 0, sizeof x);
    const char* ty = e["type"] | "";
    bool found = false; for (auto& k : KINDS) if (!strcmp(ty, k.n)) { x.kind = k.k; found = true; break; }
    if (!found) return bad("type");
    int px = e["x"] | 205, py = e["y"] | 0;
    if (px < 0 || px > 410 || py < 0 || py > 502) return bad("position");
    x.x = (int16_t)px; x.y = (int16_t)py;
    int w = e["w"] | 0, h = e["h"] | 0;
    if (w < 0 || w > 410 || h < 0 || h > 502) return bad("size w/h");
    x.w = (int16_t)w; x.h = (int16_t)h;
    int sz = e["size"] | 2; if (sz < 0 || sz > 5) return bad("size");
    x.size = (uint8_t)sz;
    int isz = e["isz"] | 0; if (isz != 0 && (isz < 16 || isz > 64)) return bad("isz");
    x.isz = (uint8_t)isz;
    x.color = 0xFFFFFF; x.color2 = 0x000000;
    if (e["color"].is<const char*>() && !parse_color(e["color"], &x.color)) return bad("color");
    if (e["color2"].is<const char*>() && !parse_color(e["color2"], &x.color2)) return bad("color2");
    const char* al = e["align"] | "center";
    if (!strcmp(al, "left")) x.align = FaceAlign::Left; else if (!strcmp(al, "right")) x.align = FaceAlign::Right; else if (!strcmp(al, "center")) x.align = FaceAlign::Center; else return bad("align");
    int r = e["radius"] | 100; if (r < 10 || r > 250) return bad("radius"); x.radius = (int16_t)r;
    if (e["text"].is<const char*>()) { const char* t = e["text"]; if (!safe_text(t, sizeof x.text - 1)) return bad("text"); os_strlcpy(x.text, sizeof x.text, t); }
    if (e["label"].is<const char*>()) { const char* t = e["label"]; if (!safe_text(t, sizeof x.label - 1)) return bad("label"); os_strlcpy(x.label, sizeof x.label, t); }
    if (e["icon"].is<const char*>()) { const char* t = e["icon"]; if (!face_icon_valid(t)) return bad("icon"); os_strlcpy(x.icon, sizeof x.icon, t); }
    if (e["tap"].is<const char*>()) { const char* t = e["tap"]; if (!face_tap_valid(t)) return bad("tap"); os_strlcpy(x.tap, sizeof x.tap, t); }
    if (!read_src(e, "value", &x.value) || !read_src(e, "badge", &x.badge) || !read_src(e, "dot", &x.dot) || !read_src(e, "labelsrc", &x.labelsrc)) return bad("source");
    if (x.kind == FaceEl::Label && !x.text[0]) return bad("label text");
    // per-kind requirements
    switch (x.kind) {
      case FaceEl::Circle: if (x.w < 24) return bad("circle w"); if (!x.h) x.h = x.w; if (!x.icon[0]) return bad("circle icon"); break;
      case FaceEl::Card: case FaceEl::Pill: case FaceEl::Chip: case FaceEl::RowNext: case FaceEl::RowNote:
        if (x.w < 40 || x.h < 24) return bad("w/h required"); break;
      case FaceEl::Ticks: case FaceEl::Numerals: case FaceEl::Hands: break;
      case FaceEl::Rings: {
        JsonArray ra = e["rings"].as<JsonArray>();
        if (ra.isNull() || ra.size() < 1 || ra.size() > 3) return bad("rings");
        if (!x.w) x.w = 20; if (x.w < 4 || x.w > 40) return bad("ring width");
        for (JsonObject ro : ra) {
          FaceRing& rr = x.ring[x.nrings];
          if (!ro["src"].is<const char*>()) return bad("ring src");
          bool ok; rr.src = face_src_from_name(ro["src"], &ok); if (!ok) return bad("ring src");
          rr.color = 0xFFFFFF; if (ro["color"].is<const char*>() && !parse_color(ro["color"], &rr.color)) return bad("ring color");
          x.nrings++;
        }
        if (x.radius - (x.nrings - 1) * (x.w + 4) < 4) return bad("rings do not fit");   // inner arc would have a negative size
        break; }
      default: break;
    }
    f->count++;
  }
  *out = *f; return true;
}

const FaceDef& face_builtin(int i) {
  static FaceDef* F = nullptr; static bool ok[8];                 // heap, not .bss: ~22 KB of internal RAM (>512 B goes to PSRAM)
  if (!F) {
    F = new FaceDef[8]();
    for (int k = 0; k < os_face_json_count && k < 8; k++) { char why[32]; ok[k] = face_parse(os_face_json_table[k], strlen(os_face_json_table[k]), &F[k], why, sizeof why); }
  }
  int n = os_face_json_count < 8 ? os_face_json_count : 8;
  if (i < 0 || i >= n || !ok[i]) i = 0;
  return F[i];
}
int face_builtin_count() { return os_face_json_count < 8 ? os_face_json_count : 8; }
