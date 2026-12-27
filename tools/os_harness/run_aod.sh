#!/bin/sh
# AOD + raise detection:  sh tools/os_harness/run_aod.sh /path/to/lvgl-9.2.2
set -e
LVGL_DIR="$1"; [ -d "$LVGL_DIR/src" ] || { echo "usage: run_aod.sh <lvgl-9.2.2 dir>"; exit 2; }
cd "$(dirname "$0")"
make -s -f Makefile.aod LVGL_DIR="$LVGL_DIR" -j4 test_aod
mkdir -p shots && ./test_aod
