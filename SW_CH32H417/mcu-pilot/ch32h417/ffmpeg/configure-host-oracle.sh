#!/bin/sh
# Build the same scalar/mono FFmpeg codec profile for the full-IQ host oracle.
set -eu

if [ "$#" -lt 2 ]; then
    echo "usage: $0 FFMPEG_SOURCE BUILD_DIR [CONFIGURE_ARGS...]" >&2
    exit 2
fi

source_dir=$1
build_dir=$2
shift 2
profile_flags=${FFMPEG_HOST_PROFILE_FLAGS:-}
extra_flags=${FFMPEG_HOST_EXTRA_CFLAGS:-}
sanitize_flags=
if [ "${FFMPEG_HOST_SANITIZE:-0}" = 1 ]; then
    sanitize_flags='-fsanitize=address,undefined -fno-omit-frame-pointer'
fi
test -x "$source_dir/configure" || {
    echo "error: FFmpeg configure script not found at $source_dir" >&2
    exit 2
}

cd "$build_dir"
"$source_dir/configure" "$@" \
    --disable-everything \
    --enable-avcodec \
    --enable-avutil \
    --enable-decoder=aac \
    --disable-avdevice \
    --disable-avfilter \
    --disable-avformat \
    --disable-swresample \
    --disable-swscale \
    --disable-programs \
    --disable-doc \
    --disable-network \
    --disable-autodetect \
    --disable-pthreads \
    --disable-w32threads \
    --disable-os2threads \
    --disable-runtime-cpudetect \
    --disable-debug \
    --disable-shared \
    --enable-static \
    --disable-asm \
    --disable-small \
    --enable-hardcoded-tables \
    --extra-cflags="-O3 -fno-short-enums -fno-math-errno -fno-trapping-math -ffp-contract=fast -DFFMPEG_MCU_SMALL_TX=1 -DFFMPEG_MCU_DRM_MONO=1 -DFFMPEG_MCU_FAST_FDNS=1 -DFFMPEG_MCU_FAST_TCX_ROTATION=1 -DFFMPEG_MCU_FAST_ACELP_GAIN=1 $sanitize_flags $profile_flags $extra_flags" \
    --extra-ldflags="$sanitize_flags $profile_flags"
