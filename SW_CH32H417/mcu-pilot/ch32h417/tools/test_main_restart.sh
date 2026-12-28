#!/bin/sh
# Exercise the real firmware entry point with host-only peripheral/decoder stubs.
set -eu
port_dir=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
root_dir=$(CDPATH= cd -- "$port_dir/../.." && pwd)
test_dir=$(mktemp -d "${TMPDIR:-/tmp}/ch32-main-restart.XXXXXX")
trap 'rm -rf "$test_dir"' EXIT HUP INT TERM
"${CXX_FOR_BUILD:-c++}" -std=gnu++11 -O2 \
  -I"$port_dir/tests/main_stubs" -I"$port_dir/include" \
  -I"$root_dir/mcu-pilot/components/dream_rx/include" \
  -I"$root_dir/fdk-aac/ports/ch32h417/include" \
  -DDREAM_XHE_CODEC_FFMPEG=1 -Dmain=firmware_main \
  -c "$port_dir/src/main.cpp" -o "$test_dir/main.o"
"${CXX_FOR_BUILD:-c++}" -std=gnu++11 -O2 \
  -I"$port_dir/include" -I"$root_dir/mcu-pilot/components/dream_rx/include" \
  "$port_dir/tests/main_restart_test.cpp" "$test_dir/main.o" \
  -o "$test_dir/main-restart-test"
"$test_dir/main-restart-test"
