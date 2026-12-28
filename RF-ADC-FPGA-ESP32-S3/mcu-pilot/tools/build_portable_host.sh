#!/bin/sh
set -eu

repo_root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
pilot_dir="$repo_root/mcu-pilot"
xaac_build="${LIBXAAC_BUILD_DIR:-$pilot_dir/build/host}"
profile="${DREAM_PORTABLE_PROFILE:-portable_float}"
jobs="${JOBS:-6}"
fixed_ofdm="${DREAM_FIXED_OFDM:-0}"
fixed_timesync="${DREAM_FIXED_TIMESYNC:-$fixed_ofdm}"
fixed_fec="${DREAM_FIXED_FEC:-0}"
host_audio="${DREAM_HOST_AUDIO:-0}"
qualification_runner="${DREAM_QUALIFICATION_RUNNER:-0}"
drop_acq_history="${DREAM_DROP_ACQ_HISTORY:-0}"

if [ -n "${BUILD_DIR:-}" ]; then
  build_dir=$BUILD_DIR
elif [ "$host_audio" = 1 ]; then
  build_dir="$pilot_dir/build/portable-host-audio"
elif [ "$qualification_runner" = 1 ]; then
  build_dir="$pilot_dir/build/qualification-runner"
else
  build_dir="$pilot_dir/build/portable-host"
fi

case "$profile" in
  portable|portable_float) ;;
  *)
    echo "DREAM_PORTABLE_PROFILE must be portable or portable_float" >&2
    exit 2
    ;;
esac

if [ ! -f "$xaac_build/libxaac_port.a" ]; then
  xaac_src="${LIBXAAC_DIR:-$pilot_dir/vendor/libxaac}"
  if [ ! -f "$xaac_src/decoder/ixheaacd_api.c" ]; then
    echo "vendored libxaac decoder is missing: $xaac_src" >&2
    exit 1
  fi
  cmake -S "$pilot_dir" -B "$xaac_build" \
    -DLIBXAAC_DIR="$xaac_src" \
    -DDREAM_XHE_MAX_CHANNELS=1 \
    -DDREAM_XHE_NO_MPS=ON \
    -DDREAM_XHE_NO_MPEGD_DRC=ON
  cmake --build "$xaac_build" -j "$jobs"
fi

fixed_config=""
if [ "$fixed_ofdm" = 1 ] || [ "$fixed_timesync" = 1 ]; then
  if [ ! -f "$xaac_build/CMakeCache.txt" ]; then
    cmake -S "$pilot_dir" -B "$xaac_build" \
      -DLIBXAAC_DIR="${LIBXAAC_DIR:-$pilot_dir/vendor/libxaac}" \
      -DDREAM_XHE_MAX_CHANNELS=1 \
      -DDREAM_XHE_NO_MPS=ON \
      -DDREAM_XHE_NO_MPEGD_DRC=ON
  fi
  cmake --build "$xaac_build" --target dream_fixed_core -j "$jobs"
fi
if [ "$fixed_ofdm" = 1 ]; then
  fixed_config="CONFIG+=fixed_ofdm"
fi
if [ "$fixed_timesync" = 1 ]; then
  fixed_config="$fixed_config CONFIG+=fixed_timesync"
fi
if [ "$fixed_fec" = 1 ]; then
  fixed_config="$fixed_config DEFINES+=DREAM_FIXED_FEC"
fi
if [ "$host_audio" = 1 ]; then
  fixed_config="$fixed_config CONFIG+=host_audio"
fi
if [ "$qualification_runner" = 1 ]; then
  fixed_config="$fixed_config CONFIG+=qualification_runner"
fi
if [ "$drop_acq_history" = 1 ]; then
  fixed_config="$fixed_config DEFINES+=DREAM_FREQ_ACQ_DROP_HISTORY"
fi

mkdir -p "$build_dir"
cd "$build_dir"
qmake "$repo_root/dream-2.3/dream.pro" \
  "CONFIG+=$profile" CONFIG+=release CONFIG-=debug CONFIG-=app_bundle \
  $fixed_config "LIBXAAC_PORT_DIR=$xaac_build" \
  "DREAM_FIXED_CORE_DIR=$xaac_build"
make -j "$jobs"

cp dream dream.stripped
case "$(uname -s)" in
  Darwin) strip -x dream.stripped ;;
  *) strip --strip-unneeded dream.stripped ;;
esac

echo "portable decoder: $build_dir/dream.stripped"
ls -lh dream dream.stripped
case "$(uname -s)" in
  Darwin) otool -L dream.stripped ;;
  Linux) ldd dream.stripped ;;
esac
