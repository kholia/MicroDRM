# Arch Linux base image from 2026-11-30. Keep the package snapshot at
# or after the base image date when updating the toolchain.
FROM archlinux:base@sha256:2c5ac1ad1892a11f26b77c0de62d15556ab4b11e97c166db9706f13e35ab77a7 AS build

# Match the DAC bench toolchain with GCC 16.2, Binutils 2.47 and Newlib.
# The pacman downloader's seccomp filter fails under amd64 emulation on ARM64.
RUN sed -i 's|^Include = /etc/pacman.d/mirrorlist$|Server = https://archive.archlinux.org/repos/2026/12/05/$repo/os/$arch|' /etc/pacman.conf \
    && pacman -Syu --disable-sandbox-syscalls --noconfirm --needed \
        diffutils gcc git make python riscv64-elf-gcc riscv64-elf-newlib \
    && pacman -Scc --noconfirm \
    && test "$(riscv64-elf-gcc -dumpfullversion)" = 16.2.0 \
    && riscv64-elf-gcc --version

WORKDIR /src
COPY Makefile ./
COPY FFmpeg/ FFmpeg/
COPY SW_CH32H417/ SW_CH32H417/

ARG BUILD_JOBS=4
# Default firmware plays 48 kHz PCM through the PCM5102 on I2S3.
RUN make -j"${BUILD_JOBS}" build-ch32h417 CH32_BUILD_DIR=/out \
    CH32_CROSS_COMPILE=riscv64-elf- \
    PCM_OUTPUT=1 USB_AUDIO=0 PCM_I2S=3 XHE_PCM_RATE=48000

FROM scratch AS firmware
COPY --from=build /out/dream-ch32h417-live.bin /
COPY --from=build /out/dream-ch32h417-v5f.elf /
