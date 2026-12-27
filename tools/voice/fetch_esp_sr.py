#!/usr/bin/env python3
"""Fetch the pinned speech components into components/ (run once, needs git and internet on the PC only).

    python tools/voice/fetch_esp_sr.py

esp-sr 2.4.7 (not 3.0.0): the version most ESP-Skainet examples pin (~2.4.7), WakeNet9 needs no esp-dl.
cJSON comes from ESP-IDF's own `json` component. Pins are full commit IDs, so the content cannot move.
"""
import os, shutil, subprocess, sys, tempfile, stat

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
PINS = [  # (component dir, repo, commit, sub-directory of the repo to vendor ('' = root), paths to check out)
    ("esp-sr", "https://github.com/espressif/esp-sr", "ae2b0bb5c0ded603e45ac17e902411c37cb32636", "",
     ["src", "include/esp32s3", "lib/esp32s3", "model/wakenet_model/wn9_hiesp", "esp-tts/esp_tts_chinese/include"]),
    ("esp-dsp", "https://github.com/espressif/esp-dsp", "196825deaa4848b2c8e87b6126491cd7fc87e5bf", "",
     ["modules"]),
    ("dl_fft", "https://github.com/espressif/esp-dl", "7e986896708fd02def018ab646b45536fa983b0c", "tools/dl_fft",
     ["tools/dl_fft"]),
]

def git(cwd, *args):
    subprocess.check_call(["git", "-C", cwd] + list(args), stdout=subprocess.DEVNULL)

def rmtree(p):  # git marks its objects read-only; Windows refuses to delete those
    def fix(func, path, _):
        os.chmod(path, stat.S_IWRITE); func(path)
    shutil.rmtree(p, onerror=fix)

def fetch(name, repo, commit, sub, paths):
    dst = os.path.join(ROOT, "components", name)
    stamp = os.path.join(dst, ".pinned_commit")
    if os.path.exists(stamp) and open(stamp).read().strip() == commit:
        print(f"{name}: already at {commit[:10]}"); return
    print(f"{name}: fetching {commit[:10]} from {repo}")
    tmp = tempfile.mkdtemp()
    try:
        git(tmp, "init", "-q")
        git(tmp, "remote", "add", "origin", repo)
        git(tmp, "config", "core.autocrlf", "false")
        git(tmp, "sparse-checkout", "set", "--cone", *paths)
        git(tmp, "fetch", "-q", "--depth", "1", "--filter=blob:none", "origin", commit)
        git(tmp, "checkout", "-q", "FETCH_HEAD")
        src = os.path.join(tmp, sub) if sub else tmp
        if os.path.exists(dst): rmtree(dst)
        shutil.copytree(src, dst, ignore=shutil.ignore_patterns(".git", ".github"))
        if sub and os.path.exists(os.path.join(tmp, "LICENSE")):      # licence sits at the repository root
            shutil.copyfile(os.path.join(tmp, "LICENSE"), os.path.join(dst, "LICENSE"))
    finally:
        rmtree(tmp)
    if name == "esp-sr":   # upstream's CMakeLists needs the component manager and runs its own flash step
        shutil.copyfile(os.path.join(ROOT, "tools", "voice", "esp-sr.CMakeLists.txt"), os.path.join(dst, "CMakeLists.txt"))
        for f in ("Kconfig.projbuild", "idf_component.yml"):
            p = os.path.join(dst, f)
            if os.path.exists(p): os.remove(p)
    elif os.path.exists(os.path.join(dst, "idf_component.yml")):
        os.remove(os.path.join(dst, "idf_component.yml"))
    open(stamp, "w").write(commit + "\n")

if __name__ == "__main__":
    for pin in PINS: fetch(*pin)
    print("done: components/esp-sr, components/esp-dsp, components/dl_fft")
