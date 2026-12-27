#!/bin/sh
# Agent 2 host tests. Usage: sh tools/os_harness/test_power.sh
set -e
cd "$(dirname "$0")/../.."
out=$(mktemp)
g++ -std=gnu++17 -Wall -Itools/os_harness/power_stubs -Iinclude \
    tools/os_harness/test_power.cpp src/os/os_power.cpp src/pmu_manager.cpp -o "$out"
"$out"; rm -f "$out"
