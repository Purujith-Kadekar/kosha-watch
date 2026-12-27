// The watch's link code behind a line protocol, so board-side Python can talk to it (see interop_watch_demo.py).
// in:  "D <hex>" DATA write | "W <hex>" widgets write | "C <hex>" voice_ctl write | "T <ms>" let time pass
//      "A <op> <id>" user action (done|adel) | "R <noteId> <hexpcm>" emit a voice note with the firmware's frame builders
// out: "ACK <hex>" | "OPS <hex>" | "VOICE <hex>" | "INFO <json>" | "STATE rev tasks alarms widgetsRev" | "." ends a reply
#include "os/ventuno_link.h"
#include "os/task_mirror.h"
#include "os/widget_store.h"
#include "os/os_storage.h"
#include "os/os_util.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <vector>
#include <iostream>
extern uint32_t g_os_ms;

static void emit(const char* tag, const uint8_t* d, size_t n) { printf("%s ", tag); for (size_t i = 0; i < n; i++) printf("%02x", d[i]); printf("\n"); }
struct Pipe : VlTransport {
  bool connected() override { return true; }
  bool notifyAck(const uint8_t* d, size_t n) override { emit("ACK", d, n); return true; }
  bool notifyOps(const uint8_t* d, size_t n) override { emit("OPS", d, n); return true; }
  bool notifyVoice(const uint8_t* d, size_t n) override { emit("VOICE", d, n); return true; }
};
static std::vector<uint8_t> unhex(const std::string& h) { std::vector<uint8_t> b; for (size_t i = 0; i + 1 < h.size(); i += 2) b.push_back((uint8_t)strtoul(h.substr(i, 2).c_str(), nullptr, 16)); return b; }
static void pump(int n) { for (int i = 0; i < n; i++) { g_os_ms += 250; ventunoLink.service(); } }

int main(int argc, char** argv) {
  std::string root = argc > 1 ? argv[1] : "/tmp/osfs_sim";
  os_fs_set_root((root + "/lfs").c_str()); os_fs_set_sd_root((root + "/sd").c_str());
  static Pipe pipe; ventunoLink.begin(&pipe, "7.1-sim"); ventunoLink.onConnected(); pump(1);
  std::string line;
  while (std::getline(std::cin, line)) {
    if (line.size() < 2) continue;
    char cmd = line[0]; std::string a = line.substr(2);
    if (cmd == 'D' || cmd == 'W' || cmd == 'C') {
      auto b = unhex(a);
      if (cmd == 'D') ventunoLink.rxData(b.data(), b.size()); else if (cmd == 'W') ventunoLink.rxWidgets(b.data(), b.size()); else ventunoLink.rxVoiceCtl(b.data(), b.size());
      pump(1);
      bool ok; uint32_t id; if (ventunoLink.takeVoiceAck(&ok, &id)) printf("VACKED %d %u\n", ok, id);
    } else if (cmd == 'T') pump(atoi(a.c_str()) / 250 + 1);
    else if (cmd == 'A') {
      size_t sp = a.find(' '); std::string op = a.substr(0, sp), id = a.substr(sp + 1);
      if (op == "done") ventunoLink.setTaskDone(id.c_str(), true); else if (op == "adel") ventunoLink.deleteAlarm(id.c_str());
    } else if (cmd == 'R') {
      size_t sp = a.find(' '); uint32_t id = (uint32_t)strtoul(a.c_str(), nullptr, 10); auto pcm = unhex(a.substr(sp + 1));
      const size_t CH = VL_MAX_WRITE - 7; uint16_t total = (uint16_t)((pcm.size() + CH - 1) / CH); uint32_t crc = os_crc32(pcm.data(), pcm.size());
      uint8_t f[VL_MAX_WRITE]; size_t n = vl_build_voice_start(f, sizeof f, id, 16000, total, crc); ventunoLink.sendVoiceFrame(f, n);
      for (uint16_t i = 0; i < total; i++) { size_t off = i * CH, m = pcm.size() - off < CH ? pcm.size() - off : CH;
        n = vl_build_voice_chunk(f, sizeof f, id, i, pcm.data() + off, m); ventunoLink.sendVoiceFrame(f, n); }
      n = vl_build_voice_end(f, sizeof f, id, total, crc, (uint32_t)pcm.size()); ventunoLink.sendVoiceFrame(f, n);
    }
    char info[220]; ventunoLink.infoJson(info, sizeof info); printf("INFO %s\n", info);
    printf("STATE %lu %d %d %lu\n.\n", (unsigned long)taskMirror.rev(), taskMirror.taskCount(), taskMirror.alarmCount(), (unsigned long)widgetStore.get().rev);
    fflush(stdout);
  }
}
