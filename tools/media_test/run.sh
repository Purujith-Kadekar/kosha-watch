#!/bin/sh
# Real sd_manager.cpp + ESP-IDF FatFs on a RAM card.
# Usage: tools/media_test/run.sh ~/.platformio/packages/framework-espidf/components/fatfs/src
cd "$(dirname "$0")" || exit 1
FF="$1"; [ -f "$FF/ff.c" ] || { echo "usage: run.sh <esp-idf>/components/fatfs/src"; exit 2; }
T=$(mktemp -d); cp "$FF/ff.c" "$FF/ff.h" "$FF/diskio.h" "$T/"; cp "$FF/ffunicode.c" "$T/"
build() {   # build <FF_USE_LFN> <out>
  cat > "$T/ffconf.h" <<C
#define FFCONF_DEF 80286
#include <stdint.h>
#define FF_FS_READONLY 0
#define FF_FS_MINIMIZE 0
#define FF_USE_FIND 0
#define FF_USE_MKFS 1
#define FF_USE_FASTSEEK 0
#define FF_USE_EXPAND 0
#define FF_USE_CHMOD 0
#define FF_USE_LABEL 0
#define FF_USE_FORWARD 0
#define FF_USE_STRFUNC 0
#define FF_PRINT_LLI 0
#define FF_PRINT_FLOAT 0
#define FF_STRF_ENCODE 0
#define FF_CODE_PAGE 437
#define FF_USE_LFN $1
#define FF_MAX_LFN 255
#define FF_LFN_UNICODE 0
#define FF_LFN_BUF 255
#define FF_SFN_BUF 12
#define FF_FS_RPATH 0
#define FF_VOLUMES 2
#define FF_STR_VOLUME_ID 0
#define FF_MULTI_PARTITION 0
#define FF_MIN_SS 512
#define FF_MAX_SS 4096
#define FF_LBA64 0
#define FF_MIN_GPT 0x10000000
#define FF_USE_TRIM 0
#define FF_FS_TINY 0
#define FF_FS_EXFAT 0
#define FF_FS_NORTC 0
#define FF_NORTC_MON 1
#define FF_NORTC_MDAY 1
#define FF_NORTC_YEAR 2026
#define FF_FS_NOFSINFO 0
#define FF_FS_LOCK 0
#define FF_FS_REENTRANT 0
#define FF_FS_TIMEOUT 1000
C
  gcc -O1 -w -c -I"$T" "$T/ff.c" -o "$T/ff.o" && gcc -O1 -w -c -I"$T" "$T/ffunicode.c" -o "$T/u.o" &&
  g++ -std=gnu++17 -O1 -g -Wall -Wno-unused-function -fsanitize=address -I"$T" -Istubs -I../../include test_media.cpp ../../src/sd_manager.cpp ../../src/os/os_media.cpp "$T/ff.o" "$T/u.o" -o "$2"
}
build 3 "$T/t" && "$T/t" | grep -E '^-- |FAIL|media:|not mounted'; s=$?
if [ "$2" = "--show-lfn-off" ]; then echo "== same card with long file names OFF (v7.2 sdkconfig)"; build 0 "$T/t0" && "$T/t0" | grep -E 'FAIL|media:'; fi
rm -rf "$T"; exit $s
