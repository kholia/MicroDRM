#!/bin/sh
# Build the scalar, mono xHE-AAC library for V5F without touching FFmpeg's tree.
set -eu

if [ "$#" -ne 4 ] && [ "$#" -ne 5 ] && [ "$#" -ne 6 ]; then
    echo "usage: $0 FFMPEG_SOURCE BUILD_DIR CROSS_PREFIX OPT_FLAGS [MARCH_FLAGS [LIBC_SPECS]]" >&2
    exit 2
fi

source_dir=$1
build_dir=$2
cross_prefix=$3
opt_flags=$4
# The trailing memalign edit paths $build_dir relative to the invoking
# shell, but the configure call below cds into it first.  Absolutize once,
# before any cd, so both uses agree.
case $build_dir in
    /*) ;;
    *)  build_dir=$(pwd)/$build_dir ;;
 esac
march_flags=${5:-"-march=rv32imafc_zicsr_zifencei -mabi=ilp32f"}
# Toolchains differ in their libc packaging: newlib needs nosys.specs for the
# link, while Ubuntu's riscv64-unknown-elf GCC must pass the picolibc specs so
# configure's compile probes find headers and the multilib libc.
libc_specs=${6:---specs=nosys.specs}
# Some SDKs already inject picolibc.ld. Select it explicitly so the compiler
# does not attach the default script twice when both specs are active.
link_specs=$libc_specs
case "$libc_specs" in
    *picolibc.specs*) link_specs="$libc_specs -T picolibc.ld" ;;
esac
# Bit-exact-safe flags: they only relax errno/trap obligations, never change
# arithmetic results.  FFMPEG_CH32_FPCONTRACT=1 adds -ffp-contract=fast,
# which may change results (fused multiply-add rounds once); it is opt-in so
# the single-precision spectrum fix can be board-qualified in isolation
# before fusing is enabled.
math_flags="-fno-math-errno -fno-trapping-math"
extra_flags=${FFMPEG_CH32_EXTRA_CFLAGS:-}
if [ "${FFMPEG_CH32_FPCONTRACT:-0}" = "1" ]; then
    math_flags="-ffp-contract=fast $math_flags"
fi
small_mode=--disable-small
if [ "$opt_flags" = -Os ]; then
    small_mode=--enable-small
fi
# --enable-small appends -Os after --extra-cflags, overriding any faster
# optimization level. Keep it only for the explicitly size-optimized build.

test -x "$source_dir/configure" || {
    echo "error: FFmpeg configure script not found at $source_dir" >&2
    exit 2
}

cd "$build_dir"
"$source_dir/configure" \
    --target-os=none \
    --arch="${FFMPEG_MCU_ARCH:-riscv32}" \
    --cross-prefix="$cross_prefix" \
    --enable-cross-compile \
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
    --pkg-config=false \
    --disable-pthreads \
    --disable-w32threads \
    --disable-os2threads \
    --disable-runtime-cpudetect \
    --disable-debug \
    --disable-shared \
    --enable-static \
    --disable-asm \
    "$small_mode" \
    --enable-hardcoded-tables \
    --extra-cflags="$march_flags $libc_specs $opt_flags -fno-short-enums -ffunction-sections -fdata-sections $math_flags -Wno-incompatible-pointer-types -DFFMPEG_MCU_SMALL_TX=1 -DFFMPEG_MCU_DRM_MONO=1 -DFFMPEG_MCU_FAST_FDNS=1 -DFFMPEG_MCU_FAST_TCX_ROTATION=1 -DFFMPEG_MCU_FAST_ACELP_GAIN=1 $extra_flags" \
    --extra-ldflags="$march_flags $link_specs"

# Use the firmware allocator for FFmpeg's 16-byte-aligned allocations.
# Both libc alignment APIs may inspect metadata owned by their own allocator.
config_h="$build_dir/config.h"
config_tmp="$build_dir/config.h.no-memalign"
sed -e 's/^#define HAVE_MEMALIGN 1$/#define HAVE_MEMALIGN 0/' \
    -e 's/^#define HAVE_POSIX_MEMALIGN 1$/#define HAVE_POSIX_MEMALIGN 0/' \
    "$config_h" > "$config_tmp"
mv "$config_tmp" "$config_h"
if ! grep -q '^#define HAVE_MEMALIGN 0$' "$config_h" ||
   ! grep -q '^#define HAVE_POSIX_MEMALIGN 0$' "$config_h"; then
    echo "error: failed to disable libc alignment allocators" >&2
    exit 2
fi
