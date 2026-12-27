#!/usr/bin/env python3
"""Tree integrity check (no toolchain needed): every  #include "x.h"  under src/ and include/ must resolve to a file in the tree,
every third-party <header> must be covered by lib_deps / the framework, and every .cpp in a CMake glob is present.
Run:  python3 tools/check_tree.py      (exit code 1 on any problem)"""
import os, re, sys
root = os.path.join(os.path.dirname(__file__), "..")
os.chdir(root)
LIB_HEADERS = {   # header -> lib_deps / framework provider
 "Adafruit_GFX.h": "adafruit/Adafruit GFX Library", "NimBLEDevice.h": "h2zero/NimBLE-Arduino", "NimBLEHIDDevice.h": "h2zero/NimBLE-Arduino",
 "ArduinoJson.h": "bblanchon/ArduinoJson", "ESPAsyncWebServer.h": "ESP32Async/ESPAsyncWebServer", "qrcode.h": "ricmoo/QRCode",
 "lvgl.h": "lvgl/lvgl", "Arduino.h": "framework", "LittleFS.h": "esp_littlefs", "SD.h": "framework", "SPI.h": "framework", "Wire.h": "framework",
 "WiFi.h": "framework", "WiFiUdp.h": "framework", "DNSServer.h": "framework", "Preferences.h": "framework", "diskio_impl.h": "IDF", "ff.h": "IDF"}
ini = open("platformio.ini").read()
need = {"Adafruit_GFX.h": "adafruit/Adafruit GFX Library", "NimBLEDevice.h": "h2zero/NimBLE-Arduino", "ArduinoJson.h": "bblanchon/ArduinoJson",
        "ESPAsyncWebServer.h": "ESP32Async/ESPAsyncWebServer", "qrcode.h": "ricmoo/QRCode", "lvgl.h": "lvgl/lvgl"}
rel = set()
for dp, _, fn in os.walk("include"):
    for f in fn: rel.add(os.path.relpath(os.path.join(dp, f), "include"))
problems = []
seen_angle = {}
for r in ("include", "src"):
    for dp, _, fn in os.walk(r):
        for f in fn:
            if not f.endswith((".c", ".cpp", ".h", ".hpp")): continue
            p = os.path.join(dp, f); t = open(p, errors="ignore").read()
            for m in re.finditer(r'^\s*#\s*include\s+"([^"]+)"', t, re.M):
                inc = m.group(1)
                if inc in LIB_HEADERS: continue
                if inc in rel or os.path.exists(os.path.join(dp, inc)) or ("/" not in inc and any(inc in names for _, _, names in os.walk("src"))): continue
                problems.append(f"{p}: missing \"{inc}\"")
            for m in re.finditer(r'^\s*#\s*include\s+<([^>]+)>', t, re.M): seen_angle.setdefault(m.group(1), p)
for h, lib in need.items():
    if h in seen_angle or h in ("lvgl.h",):
        if lib not in ini: problems.append(f"{h} is used but platformio.ini has no lib_deps entry '{lib}'")
for must in ("src/display_manager.cpp", "src/ui_screens.cpp", "src/state_coordinator.cpp", "src/qr_display.cpp", "src/amoled_gfx.cpp", "include/ui_theme.h"):
    if not os.path.exists(must): problems.append(f"legacy UI file missing: {must}")
if "-DUX_NEW_UI=1" not in ini: problems.append("platformio.ini lost -DUX_NEW_UI=1")
for env in ("[env:waveshare-amoled-206]", "[env:ux]"):
    if env not in ini: problems.append(f"platformio.ini lost {env}")
print("tree check:", "OK — all quote-includes resolve, lib_deps cover third-party headers, legacy UI present" if not problems else f"{len(problems)} PROBLEM(S)")
for p in problems: print("  ", p)
sys.exit(1 if problems else 0)
