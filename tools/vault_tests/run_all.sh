#!/bin/sh
# All vault checks. Run tools/os_harness/run_all.sh first (ui_gate links its objects).
#   sh run_all.sh <mbedtls-3.6-dir> <ArduinoJson-src-dir> <lvgl-9.2.2-dir> <electron-dir> [v6.7-firmware-dir]
set -e
HERE=$(cd "$(dirname "$0")" && pwd); cd "$HERE"
sh build.sh "$1" "$2"
T=$(mktemp -d); ./out/test_vault "$T"
node e2e.js "$4"
if [ -n "$5" ]; then
  COMPAT_ONLY=1 sh build.sh "$1" "$2" "$5" "$HERE/out/v67"
  mkdir "$T/a" "$T/b"
  ./out/compat write "$T/a" 2580 > "$T/w"; ./out/v67/compat dump "$T/a" 2580 | diff "$T/w" -
  ./out/compat edit  "$T/a" 2580 > "$T/e"; ./out/v67/compat dump "$T/a" 2580 | diff "$T/e" -
  ./out/v67/compat write "$T/b" 2580 > "$T/o"; ./out/compat dump "$T/b" 2580 | diff "$T/o" -
  echo "compat with v6.7: both directions identical"
fi
sh ui_gate.sh "$3" | grep "ui gate"
rm -rf "$T"
