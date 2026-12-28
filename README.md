# MicroDRM

The [RP2350B receiver guide](SW_RP2350/README.md) covers direct MW sampling
with embedded DecDRM and the optimized xHE-AAC decoder.

## Quick start on Linux

1. Get a **Waveshare Core2350B2** with **8 MiB PSRAM** and the USB-C adapter. [Board and adapter details](SW_RP2350/README.md#waveshare-core2350b2)
2. Install the build tools, then run `make setup-rp2350` once and `make build` from the repository root. [Build requirements](SW_RP2350/README.md#build)
3. Run `make flash`. For the first flash, hold **BOOT**, tap **RESET**, and release **BOOT** so the `RP2350` drive mounts first. [USB flashing instructions](SW_RP2350/README.md#flash-over-usb-while-the-receiver-is-running)
4. Build the RF bias circuit with two **2.2 kΩ** resistors and a **10 nF** coupling capacitor. Feed the conditioned RF into **GPIO46 (P2 pin 4)**. [RF wiring and pinout](SW_RP2350/README.md#waveshare-core2350b2)
5. Run `make listen LISTEN_BOARD=core2350b` for USB audio, then `make drm-tune` to tune to **1 MHz DRM** and watch the log. BAM!

The default UF2 is `SW_RP2350/build/core2350b-mw-sbr-split-lite-usb24-384-1300mv-qmi-trial.uf2`.
This image uses the 384 MHz overclock, 1.30 V core setting, QMI timing trial,
half-rate SBR Lite, and 24 kHz USB audio.

## CH32H417 receiver

See the [CH32H417 receiver guide](SW_CH32H417/README.md) for the Ubuntu
and macOS toolchains, firmware build commands, and DAC wiring.

For a native CH32H417 build, initialize the FFmpeg submodule and run
`make -j4 build-ch32h417`. With Docker Buildx installed, use `make docker`
(or `gmake docker`) after initializing the submodule. This builds the
1 MHz DRM30 receiver with PCM5102 DAC playback in Arch Linux using RISC-V
GCC 16.2.0. The flashable image is
`SW_CH32H417/build/docker/dream-ch32h417-live.bin`.
ARM64 hosts need Docker support for x86-64 emulation.

With a WCH-Link and `wlink`, run `make flash-ch32h417-docker` (or `gmake flash-ch32h417-docker` on macOS)
to program that image without rebuilding. If you set `DOCKER_OUTPUT_DIR`
for the build, use the same value when flashing.

## DecDRM upstreams

- https://github.com/ominotomi114/DecDRM_plus

- https://github.com/Ageres/DecDRM-fork

- https://github.com/CasualArclamp/DecDRM

## DREAM DRM upstreams

- https://github.com/Drm-tools/dream/tree/qt6

- https://github.com/Drm-tools/dream

## Upstream for fdk-aac

- https://github.com/mstorsjo/fdk-aac
