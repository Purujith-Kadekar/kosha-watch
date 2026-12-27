#!/bin/sh
# Builds and runs every WatchOS host test.  Usage: tools/os_harness/run_all.sh /path/to/lvgl-9.2.2
# Keeps going after a failure and lists the failed suites at the end.
cd "$(dirname "$0")" || exit 1
LVGL="${1:-$LVGL_DIR}"
[ -d "$LVGL/src" ] || { echo "usage: run_all.sh <lvgl-9.2.2 dir>"; exit 2; }
J="-j$(nproc 2>/dev/null || echo 2)"
FAILED=""
mkdir -p shots obj
run() {                      # run <name> <shell command>
  echo "== $1"
  if sh -c "$2" > "obj/$1.log" 2>&1; then grep -v '^\[haptic\]' "obj/$1.log" | grep -v '^make' | tail -3
  else FAILED="$FAILED $1"; grep -i -E 'fail|error' "obj/$1.log" | head -20; tail -5 "obj/$1.log"; fi
}
run logic   "make -s -f Makefile.logic test_logic test_apps && ./test_logic && ./test_apps"
run power   "sh ./test_power.sh"
run radio   "make -s -f Makefile.radio && ./test_radio"
run voice   "make -s -f Makefile.voice run"
run wake    "make -s -f Makefile.wake run"
run ventuno "make -s -f Makefile.ventuno logic"
run haptic  "sh ./run_haptic.sh"
run ui      "make -s -f Makefile.os LVGL_DIR=$LVGL $J && ./os_harness"
run kernel  "make -s -f Makefile.agent1 LVGL_DIR=$LVGL $J agent1_harness && ./agent1_harness"
run apps    "make -s -f Makefile.agent9 LVGL_DIR=$LVGL $J test"
run aod     "sh ./run_aod.sh $LVGL"
run shell   "make -s -f Makefile.shell LVGL_DIR=$LVGL $J && ./test_shell"
run unlock  "make -s -f Makefile.unlock LVGL_DIR=$LVGL $J"
run wakeonly "make -s -f Makefile.unlock LVGL_DIR=$LVGL $J wakeonly"
run music   "make -s -f Makefile.music LVGL_DIR=$LVGL $J && ./test_music"
run faces   "make -s -C ../facepack && ../facepack/facepack ../../sdcard_template/FACES/*/"
run tasksui "make -s -f Makefile.ventuno LVGL_DIR=$LVGL $J ui"
if [ -n "$FAILED" ]; then echo "FAILED:$FAILED (logs in tools/os_harness/obj/)"; exit 1; fi
echo "ALL SUITES PASSED"
