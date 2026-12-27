#!/usr/bin/env bash
# BLEstream host tests (verification layer 1: host / mock only)
# Core host test plus ESP32 adapter syntax test against mock headers
# for BOTH the core 3.3.13 API shape (BLEDevice/BLE2902) and the
# core 4.0.0 API shape (<BLE.h>). Mock results are not a substitute
# for real-core compilation; see README verification status.
set -euo pipefail
cd "$(dirname "$0")/.."
CXX="${CXX:-g++}"
CXXFLAGS="-std=c++11 -Wall -Wextra -Werror -O1 -Isrc -Ilibraries/RAMstream/src"
if [ "${BLESTREAM_SANITIZE:-0}" = "1" ]; then
  CXXFLAGS="$CXXFLAGS -fsanitize=address,undefined -fno-sanitize-recover=all"
fi
OUT="$(mktemp -d)"
trap 'rm -rf "$OUT"' EXIT
"$CXX" $CXXFLAGS tests/host_test.cpp -o "$OUT/host_test"
"$OUT/host_test"
for core in 3 4; do
  echo "adapter syntax test (mock ESP32 core ${core}.x API shape)"
  "$CXX" $CXXFLAGS -DARDUINO_ARCH_ESP32 -DBLESTREAM_MOCK_CORE=$core \
    -Itests/mock_esp32 tests/mock_esp32/adapter_syntax_test.cpp \
    -o "$OUT/adapter_syntax_test_$core"
  "$OUT/adapter_syntax_test_$core"
done
