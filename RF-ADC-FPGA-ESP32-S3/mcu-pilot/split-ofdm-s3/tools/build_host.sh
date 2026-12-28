#!/bin/sh
set -eu

repo_root=$(CDPATH= cd -- "$(dirname -- "$0")/../../.." && pwd)
pilot_dir="$repo_root/mcu-pilot"
xaac_build="${LIBXAAC_BUILD_DIR:-$pilot_dir/build/split-ofdm-host-codec}"
fixed_ofdm="${SPLIT_HOST_FIXED_OFDM:-0}"
if [ -n "${SPLIT_HOST_BUILD_DIR:-}" ]; then
  build_dir=$SPLIT_HOST_BUILD_DIR
elif [ "$fixed_ofdm" = 1 ]; then
  build_dir="$pilot_dir/split-ofdm-s3/build/host-fixed-ofdm"
else
  build_dir="$pilot_dir/split-ofdm-s3/build/host"
fi
jobs="${JOBS:-6}"

if [ ! -f "$xaac_build/libxaac_port.a" ]; then
  cmake -S "$pilot_dir" -B "$xaac_build" \
    -DLIBXAAC_DIR="$pilot_dir/vendor/libxaac" \
    -DDREAM_XHE_MAX_CHANNELS=1 \
    -DDREAM_XHE_COMPILED_CHANNELS=2 \
    -DDREAM_XHE_COMPILED_ELEMENTS=2 \
    -DDREAM_XHE_MPS_MAX_TIME_SLOTS=32 \
    -DDREAM_XHE_NO_MPS=ON -DDREAM_XHE_NO_MPEGD_DRC=ON
  cmake --build "$xaac_build" --target xaac_port -j "$jobs"
fi

fixed_config=""
if [ "$fixed_ofdm" = 1 ]; then
  cmake --build "$xaac_build" --target dream_fixed_core -j "$jobs"
  fixed_config="CONFIG+=fixed_ofdm DREAM_FIXED_CORE_DIR=$xaac_build"
fi

mkdir -p "$build_dir"
"${CXX:-c++}" -std=c++17 -O2 -Wall -Wextra \
  "$pilot_dir/split-ofdm-s3/host/iq_shift_q15.cpp" \
  -o "$build_dir/iq_shift_q15"
cd "$build_dir"
qmake "$repo_root/dream-2.3/dream.pro" \
  CONFIG+=portable_float CONFIG+=split_ofdm_host CONFIG+=release \
  CONFIG-=debug CONFIG-=app_bundle \
  $fixed_config "LIBXAAC_PORT_DIR=$xaac_build"
make -j "$jobs"
echo "split-OFDM host frontend: $build_dir/dream"
echo "split-OFDM fixed OFDM oracle: $fixed_ofdm"
echo "split-OFDM Q15 IQ shifter: $build_dir/iq_shift_q15"
