#!/usr/bin/env python3
"""Drive the watch's link code with the board demo's own framing (protocol_v2.py, board_demo.py, mock_watch.py).

This is a stand-in for the board, NOT the real watch_sync.py (which is not part of watch_demo.zip).
    make -f Makefile.ventuno sim && python3 -I interop_watch_demo.py /path/to/watch_demo ./obj/ventuno/ventuno_watch_sim
"""
import importlib, json, pathlib, shutil, struct, subprocess, sys, tempfile

demo = pathlib.Path(sys.argv[1]).resolve()
sim = str(pathlib.Path(sys.argv[2]).resolve())
sys.path.insert(0, str(demo.parent))
pkg = demo.name
p2 = importlib.import_module(pkg + ".protocol_v2")
mock_watch = importlib.import_module(pkg + ".mock_watch")
board_demo = importlib.import_module(pkg + ".board_demo")

failed = passed = 0
def check(cond, what):
    global failed, passed
    if cond: passed += 1
    else: failed += 1; print("  FAIL", what)

root = tempfile.mkdtemp(prefix="ventuno_interop_")
(pathlib.Path(root) / "lfs").mkdir(); (pathlib.Path(root) / "sd").mkdir()
proc = subprocess.Popen([sim, root], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)

def cmd(line):
    proc.stdin.write(line + "\n"); proc.stdin.flush()
    out = []
    while True:
        l = proc.stdout.readline().rstrip("\n")
        if l in (".", ""): return out
        out.append(l.split(" ", 1))

def pick(out, tag): return [v for t, v in out if t == tag]

class Link:
    def __init__(self): self.out = []
    def write_data(self, frames):
        for f in frames: self.out += cmd("D " + f.hex())
    def write_widgets(self, frames):
        for f in frames: self.out += cmd("W " + f.hex())

PLANNER = {
    "rev": 67,
    "tasks": [{"id": "Ld326f87a6f8", "title": "cli todo", "date": "2026-11-21", "time": "", "end": "", "done": False, "src": "cloud"},
              {"id": "t3", "title": "revise \u0915\u0902\u092a\u094d\u092f\u0942\u091f\u0930 networks", "date": "2026-12-04", "time": "18:00", "end": "", "done": False, "src": "board"}],
    "alarms": [{"id": "V6639ad72cd0", "label": "5 variable KMap", "type": "reminder", "kind": "once", "time": "20:00", "date": "2026-12-06",
                "weekdays": 0, "melody": 6, "enabled": True, "next": "2026-12-06T20:00", "src": "cloud"}],
}
def build_snapshot(): return {"v": 1, "rev": PLANNER["rev"], "tasks": PLANNER["tasks"], "alarms": PLANNER["alarms"]}
board_demo.build_snapshot = build_snapshot

# 1. tasks + reminders, pushed by the demo's own push_snapshot
link = Link(); info = board_demo.push_snapshot(link)
session_ops = list(link.out)
acks = pick(link.out, "ACK")
check(acks and bytes.fromhex(acks[-1]) == mock_watch.ack_snapshot(True, 67, 2, 1), "snapshot ACK bytes")
got = json.loads(pick(link.out, "INFO")[-1])
check(got["rev"] == 67 and got["tasks"] == 2 and got["alarms"] == 1 and got["bytes"] == info["bytes"], "INFO after snapshot")

# 2. widgets, pushed by the demo's own push_widgets (weather and focus data are stand-ins)
board_demo.build_widgets = lambda: {"v": 2, "rev": 67, "clock": "2026-12-03T20:35:00+0530",
    "weather": {"ok": True, "city": "Bengaluru", "temp_c": 22.7, "humidity": 71, "wind_kmh": 14.3, "condition": "clear skies", "at": "2026-12-03T20:30"},
    "next": None, "focus": {"events": 3, "off_task": 1, "focus_pct": 66.7}, "counts": {"tasks": 2, "done": 0}}
link = Link(); board_demo.push_widgets(link)
check(pick(link.out, "STATE")[-1].split()[3] == "67", "widgets committed")

# 3. ops from the watch
out = cmd("T 4000") + cmd("A done Ld326f87a6f8") + cmd("A adel V6639ad72cd0") + cmd("T 4000")
ops = [json.loads(l) for l in b"".join(bytes.fromhex(v) for v in pick(session_ops + out, "OPS")).decode().splitlines()]
check({"op": "task.done", "id": "Ld326f87a6f8"} in ops, "task.done op")
check({"op": "alarm.del", "id": "V6639ad72cd0"} in ops, "alarm.del op")
check({"op": "widget.refresh", "id": ""} in ops and {"op": "want", "id": ""} in ops, "widget.refresh and want")
# the board applies them and answers the want
PLANNER["tasks"][0]["done"] = True; PLANNER["alarms"] = []; PLANNER["rev"] = 68
link = Link(); board_demo.push_snapshot(link)
check(bytes.fromhex(pick(link.out, "ACK")[-1]) == mock_watch.ack_snapshot(True, 68, 2, 0), "ACK after applying ops")
out = cmd("T 40000")
check(not any(b'"task.done"' in bytes.fromhex(v) for v in pick(out, "OPS")), "confirmed op is not re-sent")

# 4. voice note: firmware frame builders -> demo reassembler -> WAV, then the board's VACK
pcm = bytes(range(256)) * 40
out = cmd("R 1796310457 " + pcm.hex())
frames = [bytes.fromhex(v) for v in pick(out, "VOICE")]
nid, sr, enc, got_pcm = p2.reassemble_voice(frames)
check((nid, sr, enc) == (1796310457, 16000, 1) and got_pcm == pcm, "voice reassembles on the board side")
check(frames == p2.voice_start(1796310457, pcm), "voice frames byte-identical to the demo's")
wav = p2.wav_from_pcm(got_pcm); check(wav[:4] == b"RIFF" and wav[8:12] == b"WAVE", "wav header")
out = cmd("C " + p2.encode_voice_ack(True, 1796310457).hex())
check(pick(out, "VACKED") == ["1 1796310457"], "VACK parsed")

proc.stdin.close(); proc.wait(); shutil.rmtree(root)
print(f"{passed} passed, {failed} failed")
sys.exit(1 if failed else 0)
