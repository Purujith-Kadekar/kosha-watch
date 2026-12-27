#!/bin/sh
# Vibration driver:  sh tools/os_harness/run_haptic.sh
set -e
cd "$(dirname "$0")"
mkdir -p obj
g++ -std=gnu++17 -O1 -w -Ihaptic_stubs -I../ux_harness/stubs/modeinfo_deps -I../../include test_haptic.cpp ../../src/haptic_manager.cpp -o test_haptic
./test_haptic
