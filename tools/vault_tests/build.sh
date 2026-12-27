#!/bin/sh
# Builds the vault host tools from the real firmware sources.
#   sh build.sh <mbedtls-3.6-dir> <ArduinoJson.h dir> [firmware-dir] [outdir]
set -e
MBED=$1; AJ=$2; HERE=$(cd "$(dirname "$0")" && pwd); FW=${3:-$HERE/../..}; OUT=${4:-$HERE/out}
mkdir -p "$OUT/obj"
if [ ! -f "$OUT/libmbed.a" ]; then
  for f in "$MBED"/library/*.c; do cc -O2 -w -I"$MBED/include" -I"$MBED/library" -c "$f" -o "$OUT/obj/$(basename "$f" .c).o"; done
  ar rcs "$OUT/libmbed.a" "$OUT"/obj/*.o
fi
INC="-I$HERE/stubs -I$FW/include -I$MBED/include -I$AJ"
SRC="$FW/src/vault_manager.cpp $FW/src/crypto_utils.cpp $FW/src/passkey_manager.cpp $FW/src/error_framework.cpp $FW/src/secure_session.cpp $HERE/host.cpp"
CXX="g++ -std=gnu++17 -O1 -g -w -pthread -DARDUINOJSON_ENABLE_STD_STRING=1"
$CXX $INC $SRC "$HERE/compat.cpp" "$OUT/libmbed.a" -o "$OUT/compat"
if [ "${COMPAT_ONLY:-0}" = 0 ]; then
  $CXX $INC $SRC "$HERE/test_vault.cpp" "$OUT/libmbed.a" -o "$OUT/test_vault"
  $CXX $INC $SRC "$FW/src/serial_protocol.cpp" "$HERE/devsim.cpp" "$OUT/libmbed.a" -o "$OUT/devsim"
fi
