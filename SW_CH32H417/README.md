# CH32H417 DRM30 receiver

The WCH CH32H417WEU6 samples RF directly on PA3. After the V3F core starts
the V5F, the V5F handles digital downconversion, DREAM 2.3 demodulation,
and FFmpeg xHE-AAC decoding. The default firmware receives a centered
1 MHz DRM30 channel and plays 48 kHz audio through a PCM5102 DAC. The
444.444 ksps ADC profile uses bandpass sampling. Use a channel-selective
RF front end for antenna reception to reject signals that would alias into
the same band. See the [ferrite antenna and J310 front-end notes](../HW/ferrite-front-end.md)
for the antenna path and the PA3 coupling network.

| Signal | CH32H417 | Connection |
| --- | --- | --- |
| RF input | PA3 | AC-coupled RF, biased to the ADC midrail |
| I²S LRCK | PA4 | PCM5102 LRCK or WS |
| I²S BCK | PC10 | PCM5102 BCK |
| I²S data | PB2 | PCM5102 DIN |
| Ground | GND | RF return and DAC ground |

The DAC profile uses native USB for status telemetry. Audio goes over I²S.

## Install the build tools

### Ubuntu 26.04 LTS

Install the native build tools and Ubuntu's RISC-V bare-metal compiler with
its Picolibc C and C++ libraries. The RISC-V packages are in Ubuntu's Universe
repository.

```sh
sudo apt-get update
sudo apt-get install build-essential git python3 gcc-riscv64-unknown-elf \
  picolibc-riscv64-unknown-elf libstdc++-riscv64-unknown-elf-dev \
  libstdc++-riscv64-unknown-elf-picolibc
```

### Older Ubuntu releases

If your Ubuntu release lacks the RISC-V C++ packages, install the native
tools with APT and use the xPack cross compiler below.

```sh
sudo apt-get update
sudo apt-get install build-essential git python3 curl ca-certificates
```

### macOS

Install the Xcode Command Line Tools once with `xcode-select --install`,
then use Homebrew for GNU Make, GNU core utilities and Python.

```sh
brew install make coreutils python
export PATH="$(brew --prefix coreutils)/libexec/gnubin:$PATH"
```

### xPack cross compiler for macOS and older Ubuntu releases

The xPack GNU RISC-V Embedded GCC bundle provides C++, RV32 hard-float
multilib, newlib-nano and bare-metal binutils.

```sh
# Select the archive for an x86-64 or ARM64 Ubuntu or macOS host.
case "$(uname -sm)" in
  "Linux x86_64") xpack_host=linux-x64 ;;
  "Linux aarch64") xpack_host=linux-arm64 ;;
  "Darwin x86_64") xpack_host=darwin-x64 ;;
  "Darwin arm64") xpack_host=darwin-arm64 ;;
esac

xpack_version=15.2.0-1
xpack_name="xpack-riscv-none-elf-gcc-$xpack_version"
xpack_archive="$xpack_name-$xpack_host.tar.gz"
xpack_dir="$HOME/.local/opt"
mkdir -p "$xpack_dir"
curl -fL "https://github.com/xpack-dev-tools/riscv-none-elf-gcc-xpack/releases/download/v$xpack_version/$xpack_archive" \
  -o "$xpack_dir/$xpack_archive"
tar -xzf "$xpack_dir/$xpack_archive" -C "$xpack_dir"
export PATH="$xpack_dir/$xpack_name/bin:$PATH"
riscv-none-elf-gcc --version
```

The build detects compatible RISC-V GNU toolchains on `PATH`. Platform
archives and checksums are listed in the [xPack release](https://github.com/xpack-dev-tools/riscv-none-elf-gcc-xpack/releases/tag/v15.2.0-1).

## Build

Run from the MicroDRM repository root. The receiver builds against the
revision pinned by the sibling `FFmpeg/` submodule.

```sh
git submodule update --init -- FFmpeg
make -j4
```

Use `gmake -j4` on macOS. To build from this directory, use the same Make
command after initializing the submodule from the repository root.
For an HTTPS checkout of the submodule, run
`git -c 'url.https://github.com/.insteadOf=git@github.com:' submodule update --init -- FFmpeg`.

The build audits the memory layout and packages both cores into
`SW_CH32H417/build/dac/dream-ch32h417-live.bin`. To program it with a
WCH-Link and `wlink`, run `make flash-ch32h417` from the repository root
(or `gmake flash-ch32h417` on macOS).

Set `CH32_FFMPEG_SRC=/path/to/ffmpeg` to use a different compatible checkout,
or `CH32_CROSS_COMPILE=/path/to/riscv-none-elf-` to select a specific
toolchain. To explicitly select Ubuntu's compiler, pass
`CH32_CROSS_COMPILE=riscv64-unknown-elf-`. Use a fresh `CH32_BUILD_DIR`
when switching toolchains, FFmpeg source directories, or build flags.

## Build with Docker

Install Docker with Buildx and run these commands from the MicroDRM root.

```sh
git submodule update --init -- FFmpeg
make docker
```

Use `gmake docker` on macOS. Docker builds and audits both cores using
Arch Linux with the RISC-V GCC 16.2.0, Binutils 2.47, and Newlib toolchain.
The base image and package snapshot are pinned in the Dockerfile. The
build runs in a `linux/amd64` container and uses emulation on ARM64 hosts.
The default build tunes to 1 MHz and sends 48 kHz PCM over I²S to the
PCM5102 using the wiring above. The native USB connection carries status
telemetry. Docker exports `dream-ch32h417-live.bin` and the V5F debug ELF to
`SW_CH32H417/build/docker/`.

Set `DOCKER_BUILD_JOBS` to change the compile parallelism or
`DOCKER_OUTPUT_DIR` to export to a different directory.

The native and Docker builds both audit the linked V5F ELF. For the Docker
DAC profile, the audit checks the RF downconverter and selected xHE-AAC
routines in instruction RAM (ITCM), including the flash source and address
range used by startup to copy them there. It also checks that the ADC and
I²S DMA buffers are in shared SRAM and that the DAC reserve stays in DTCM
and shared SRAM. It checks the DAC reserve bank sizes as well. A failed
audit reports the symbol, section, or buffer size that needs attention.

## PCM5102 bench reference

The December 4 bench image, `ch32h417-1mhz-pcm5102-burst-reserve.bin`,
comes from dream-v3's `ch32h417-reception` branch at revision
`6ddaa89bb07de59557db5577df8f1699fab8da4c`. It uses a 9,216-frame mono
PCM reserve and leaves 80 ms of room in the IQ ring before starting an
xHE-AAC decode. Both changes are in this tree. The bench run recorded
zero additional DAC underruns over five minutes of locked playback.
[Reference binary](https://github.com/kholia/dream-v3/raw/6ddaa89bb07de59557db5577df8f1699fab8da4c/ch32h417-1mhz-pcm5102-burst-reserve.bin) ·
[Bench measurements](https://github.com/kholia/dream-v3/blob/4de8cc9e4e2ee737afcab6cea982ce5a97d0f352/paper/ieee-tbc/results/ch32-20261204/README.md)

Reference SHA-256

```text
62ba2f714f9f05a9f99dec6c6b6030e26aef11c0773ce345422d21a332999546
```

The reference binary is also checked in at the repository root. To flash
that image explicitly from the root, run
`make flash-ch32h417-docker DOCKER_FIRMWARE=ch32h417-1mhz-pcm5102-burst-reserve.bin`.

The bench used Arch RISC-V GCC 16.2.0 for V5F and a prebuilt Zephyr SDK
1.0.1 GCC 14.3.0 bootstrap for V3F. Docker builds both cores with Arch
GCC 16.2.0. The V3F bootstrap occupies the first 64 KiB of the combined
image and starts the V5F receiver at offset `0x10000`.

An exact rebuild of the bench binary also used the V5F object order
from the bench link command and the original source path embedded by
Journaline. Builds in a different directory can have different
addresses and binary hashes even with the same source revision.

The bench used FFmpeg revision `816885b6bd`. MicroDRM's FFmpeg
revision `e2680f8759` includes the same two-coefficient QMF correction
and a later SBR refactor. To compare the codec revisions with the same
MicroDRM receiver and bootstrap sources, build both natively with Arch
RISC-V GCC 16.2.0. The commands below extract the historical FFmpeg
revision from a checkout that has it, without switching that checkout's
branch or changing the submodule.

```sh
bench_ffmpeg=$(mktemp -d)
git -C "$HOME/repos/ffmpeg" archive 816885b6bd | tar -x -C "$bench_ffmpeg"
make build-ch32h417 CH32_CROSS_COMPILE=riscv64-elf- \
  CH32_BUILD_DIR="$PWD/SW_CH32H417/build/current-codec"
make build-ch32h417 CH32_CROSS_COMPILE=riscv64-elf- \
  CH32_FFMPEG_SRC="$bench_ffmpeg" \
  CH32_BUILD_DIR="$PWD/SW_CH32H417/build/bench-codec"
```

Keep each binary with its matching V5F ELF. Compare the same signal
after full DRM lock and active DAC playback. The USB profiler reports
interval deltas for DAC underruns (`pcm_underruns`), IQ restarts (`iqr`),
and compressed-audio overruns (`aov`).

To also reproduce the bench bootstrap from source, set
`CH32_V3F_BOOT_CROSS_COMPILE` to the Zephyr SDK's
`/path/to/bin/riscv64-zephyr-elf-` prefix and use a separate
`CH32_BUILD_DIR`. This selects the compiler for the V3F launcher.

### 1 MHz cabled TX–RX loopback

```text
HackRF RF output → SMA cable → 10 dB attenuator → 3 dB attenuator
                 → CH32H417 AC-coupled RF input → PA3 (ADC1 channel 3)
```

The two inline attenuators provide **13 dB of nominal attenuation**. Connect
the coax shield to receiver ground at the RF input. The receiver's coupling
network feeds PA3 with its ADC midrail bias. DecDRM transmits the 1 MHz DRM30
signal using the [HackRF station configuration](../DecDRM/examples/station-tx-hack-rf-am.toml).

In the 1 MHz cabled loopback, the Docker build with FFmpeg `816885b6bd`
still glitched after relinking in bench order. With that firmware held
fixed, reducing inline attenuation raised SNR from 12.36 to 17.12 dB
and MSC weighted MER from 10.83 to 15.55 dB. The glitches stopped in
the listening check.

## Source and provenance

- `dream-2.3/` contains the DREAM sources and Qt project.
- `mcu-pilot/ch32h417/` contains the receiver port, linker script, tests,
  and diagnostic tools. Neighboring directories supply the bootstrap and
  shared receiver code. Some replay tests require local IQ or codec fixtures.
- `EVT/` contains the WCH SDK files used by the firmware. `fdk-aac/` contains
  the FDK port and its source. The default image uses the shared allocator
  from the FDK port and selects FFmpeg for decoding.

The firmware and DREAM sources come from "dream-2.3". The `FFmpeg/` submodule
provides the DRM xHE-AAC support, the corrected QMF analysis and the MCU
optimizations used by the DAC firmware.

See [DREAM's COPYING](dream-2.3/COPYING), the [FDK notice](fdk-aac/NOTICE),
the FFmpeg license files in the submodule, and the copyright and usage
notices in the WCH SDK files.
