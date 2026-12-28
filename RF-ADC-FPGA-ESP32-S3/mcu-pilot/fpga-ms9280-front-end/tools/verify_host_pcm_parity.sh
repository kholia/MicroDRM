#!/bin/sh
set -eu

project_root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
repo_root=$(CDPATH= cd -- "$project_root/../.." && pwd)
capture="${1:-$project_root/build/verilator/candidate/equalized.frames}"
build_root="${HOST_FDK_PARITY_BUILD:-$project_root/build/host-fdk-parity}"
fdk_build="$build_root/fdk"
fdk_prefix="$build_root/install"
dream_build="$build_root/dream"
jobs="${JOBS:-6}"
expected="${EXPECTED_PCM_HASH:-3c9faeef3836766f}"
expected_samples="${EXPECTED_PCM_SAMPLES:-844800}"
configure_log="$build_root/fdk-configure.log"
build_log="$build_root/fdk-build.log"
dream_log="$build_root/dream-build.log"

test -s "$capture" || { echo "equalized capture missing: $capture" >&2; exit 2; }
capture_dir=$(CDPATH= cd -- "$(dirname -- "$capture")" && pwd)
capture="$capture_dir/$(basename -- "$capture")"
command -v cmake >/dev/null || { echo "cmake is required" >&2; exit 2; }
command -v qmake >/dev/null || { echo "qmake is required" >&2; exit 2; }
mkdir -p "$build_root"

platform_args=""
if [ "$(uname -s)" = Darwin ]; then
  platform_args="-D CMAKE_OSX_DEPLOYMENT_TARGET=15.0"
fi

if ! cmake -S "$repo_root/fdk-aac" -B "$fdk_build" \
  -D CMAKE_BUILD_TYPE=Release -D BUILD_SHARED_LIBS=OFF \
  -D BUILD_PROGRAMS=OFF \
  -D CMAKE_INSTALL_LIBDIR=lib \
  -D CMAKE_CXX_FLAGS=-DFDK_FORCE_PORTABLE_ARITH=1 $platform_args \
  >"$configure_log" 2>&1; then
  tail -80 "$configure_log" >&2
  exit 1
fi
if ! cmake --build "$fdk_build" -j "$jobs" >"$build_log" 2>&1 ||
   ! cmake --install "$fdk_build" --prefix "$fdk_prefix" >>"$build_log" 2>&1; then
  tail -80 "$build_log" >&2
  exit 1
fi

mkdir -p "$dream_build"
cd "$dream_build"
if ! qmake "$repo_root/dream-2.3/dream.pro" \
  CONFIG+=portable_float CONFIG+=release CONFIG-=debug CONFIG-=app_bundle \
  CONFIG+=fdk_xhe CONFIG+=qualification_runner \
  DEFINES+=DREAM_FIXED_FEC \
  "FDK_AAC_PREFIX=$fdk_prefix" \
  "FDK_AAC_STATIC_LIB=$fdk_prefix/lib/libfdk-aac.a" \
  >"$dream_log" 2>&1 || ! make -j "$jobs" >>"$dream_log" 2>&1; then
  tail -80 "$dream_log" >&2
  exit 1
fi

result=$(./dream --ofdm-wire "$capture" 24000)
printf '%s\n' "$result"
case "$result" in
  *"pcm=$expected_samples"*"pcm_rate=48000 channels=2 hash=$expected sink_errors=0"*) ;;
  *) echo "portable ARM64 host FDK PCM parity reference failed" >&2; exit 1 ;;
esac
echo "PASS: portable host FDK PCM hash=$expected"
