#!/bin/sh
# Run after tools/os_harness has been built (run_all.sh):  sh ui_gate.sh <lvgl-9.2.2-dir>
set -e
HERE=$(cd "$(dirname "$0")" && pwd); FW=$HERE/../..; H=$FW/tools/os_harness; LVGL=$1; S=$FW/tools/ux_harness/stubs
INC="-DLV_CONF_INCLUDE_SIMPLE -DOS_ENABLED=1 -I$S/modeinfo_deps -I$S/ricmoo_qrcode -I$FW/include -I$LVGL -I$LVGL/src -I$H -I$H/third_party"
mkdir -p "$HERE/out/shots"
g++ -std=gnu++17 -O1 -w $INC -c "$HERE/ui_gate.cpp" -o "$HERE/out/ui_gate.o"
g++ "$HERE/out/ui_gate.o" $(find "$H/obj/lv" "$H/obj/os" "$H/obj/ux" -name '*.o') "$H/obj/os_port_host.o" "$H/obj/qr.o" "$H/obj/host_shim.o" -o "$HERE/out/ui_gate" -lm
cd "$HERE/out" && ./ui_gate
