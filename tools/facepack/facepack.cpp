// facepack — checks watch-face packs on a PC before they go on the SD card.
// It runs the SAME parser as the firmware (src/os/face_pack.cpp), so "OK" here means the watch will load the pack.
// Warnings are things the watch loads but will draw wrongly.
//   usage: facepack <pack folder | face.json> ...      exit code: 0 all OK, 1 a pack was rejected, 2 usage
#include "os/face_pack.h"
#include <ArduinoJson.h>
#include <sys/stat.h>
#include <stdio.h>
#include <string.h>
#include <string>

void os_logf(const char*, ...) {}

static std::string base_name(std::string p) {
  while (p.size() > 1 && p.back() == '/') p.pop_back();
  size_t s = p.find_last_of('/'); return s == std::string::npos ? p : p.substr(s + 1);
}

static void lint(const std::string& json, const FaceDef& f) {
  int hands = 0;
  for (int i = 0; i < f.count; i++) {
    const FaceElement& e = f.el[i];
    auto warn = [&](const char* m) { printf("  warning: element %d: %s\n", i + 1, m); };
    if (e.kind == FaceEl::Hands && ++hands == 2) warn("only the last \"hands\" element is drawn");
    if (e.size == 5 && (e.kind == FaceEl::Date || e.kind == FaceEl::NextTask || e.kind == FaceEl::Weather))
      warn("size 5 has digits only (plus : % . - space A M P): this text will have missing letters");
    if (e.size == 5 && e.kind == FaceEl::Label && strspn(e.text, " %-.0123456789:AMP") != strlen(e.text))
      warn("size 5 cannot draw all letters of this label");
    bool boxed = e.kind == FaceEl::Circle || e.kind == FaceEl::Card || e.kind == FaceEl::Pill || e.kind == FaceEl::Chip ||
                 e.kind == FaceEl::RowNext || e.kind == FaceEl::RowNote;
    if (boxed && (e.x + e.w > 410 || e.y + (e.h ? e.h : e.w) > 502)) warn("reaches outside the 410x502 screen");
    if (e.kind == FaceEl::RowNote && e.w < 160) warn("row_note narrower than 160 px has no room for its text");
    if (e.kind == FaceEl::Card && e.h < 110) warn("card shorter than 110 px: icon and value overlap");
  }
  // the parser ignores keys it does not know, so a typo silently falls back to the default
  static const char* const KEYS[] = {"type","x","y","w","h","size","isz","color","color2","align","radius","text","label",
                                     "icon","tap","value","badge","dot","labelsrc","rings", nullptr};
  JsonDocument d; if (deserializeJson(d, json)) return;
  int i = 0;
  for (JsonObject e : d["elements"].as<JsonArray>()) {
    i++;
    for (JsonPair kv : e) {
      bool known = false; for (int k = 0; KEYS[k]; k++) if (!strcmp(kv.key().c_str(), KEYS[k])) known = true;
      if (!known) printf("  warning: element %d: unknown key \"%s\" (ignored by the watch)\n", i, kv.key().c_str());
    }
  }
}

int main(int argc, char** argv) {
  if (argc < 2) { fprintf(stderr, "usage: facepack <pack folder | face.json> ...\n"); return 2; }
  int bad = 0;
  for (int a = 1; a < argc; a++) {
    std::string path = argv[a], folder;
    struct stat st;
    if (stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode)) { folder = base_name(path); path += "/face.json"; }
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) { printf("%s: REJECTED (cannot read)\n", path.c_str()); bad++; continue; }
    std::string json; char buf[4096]; size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0 && json.size() <= 4 * FACE_MAX_JSON) json.append(buf, n);
    fclose(f);
    if (folder.size() >= 24) { printf("%s: REJECTED (folder name must be shorter than 24 characters)\n", argv[a]); bad++; continue; }
    if (!folder.empty() && folder[0] == '.') { printf("%s: REJECTED (folders starting with . are skipped)\n", argv[a]); bad++; continue; }
    FaceDef* def = new FaceDef(); char why[32] = "";
    if (json.size() > FACE_MAX_JSON) { printf("%s: REJECTED (%zu bytes, limit %d)\n", path.c_str(), json.size(), FACE_MAX_JSON); bad++; }
    else if (!face_parse(json.data(), json.size(), def, why, sizeof why)) { printf("%s: REJECTED (%s)\n", path.c_str(), why); bad++; }
    else { printf("%s: OK \"%s\", %d elements\n", path.c_str(), def->name, def->count); lint(json, *def); }
    delete def;
  }
  return bad ? 1 : 0;
}
