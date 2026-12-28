#!/bin/sh
set -eu

repo_root=$(CDPATH= cd -- "$(dirname -- "$0")/../../.." && pwd)
image="${ESP_IDF_IMAGE:-espressif/idf:release-v6.1}"
case "$(uname -m)" in
  arm64|aarch64) native_platform=linux/arm64 ;;
  *) native_platform=linux/amd64 ;;
esac
platform="${ESP_IDF_PLATFORM:-$native_platform}"
build_dir="${ESP_IDF_BUILD_DIR:-build/esp32s3-split-ofdm-static-8m}"
sdkconfig="${ESP_SDKCONFIG:-$build_dir/sdkconfig}"
xhe_codec="${DREAM_XHE_CODEC:-fdk}"
fpga_boot="${DREAM_AGM_FPGA_BOOT:-0}"
external_fpga="${DREAM_EXTERNAL_FPGA_CONFIGURED:-0}"
fpga_equalized="${DREAM_FPGA_EQUALIZED_SOURCE:-0}"
fpga_ofdm="${DREAM_FPGA_OFDM_SOURCE:-0}"
fpga_rbf="${DREAM_AGM_FPGA_RBF:-/project/mcu-pilot/fpga-ms9280-front-end/build/mode-a-fft-production-ag16k/ms9280_mode_a_fft_ag16k_slave.rbf}"
case "$xhe_codec" in
  fdk|libxaac) ;;
  *) echo "DREAM_XHE_CODEC must be fdk or libxaac" >&2; exit 2 ;;
esac
if [ "$xhe_codec" = fdk ]; then
  xhe_arena_bytes=0
else
  xhe_arena_bytes="${DREAM_XHE_STATIC_ARENA_BYTES:-3735552}"
fi

docker run --rm --platform "$platform" \
  -v "$repo_root:/project" \
  -w /project/mcu-pilot/split-ofdm-s3 \
  -u "$(id -u):$(id -g)" \
  -e HOME=/tmp -e IDF_GIT_SAFE_DIR=/project -e DREAM_XHE_CODEC="$xhe_codec" \
  "$image" \
  idf.py -B "$build_dir" -D IDF_TARGET=esp32s3 \
  -D SDKCONFIG="$sdkconfig" -D SDKCONFIG_DEFAULTS=sdkconfig.defaults \
  -D DREAM_FIXED_OFDM=0 -D DREAM_FIXED_TIMESYNC=0 \
  -D DREAM_FIXED_FEC=0 -D DREAM_ESP32_DUAL_CORE_AUDIO=1 \
  -D DREAM_ESP32_FAST_MATH="${DREAM_ESP32_FAST_MATH:-1}" \
  -D DREAM_ESP32_AUDIO_STACK_PSRAM=0 \
  -D DREAM_ESP32_AUDIO_JOB_QUEUE_DEPTH=8 \
  -D DREAM_ESP32_AUDIO_RESULT_QUEUE_DEPTH=8 \
  -D DREAM_ESP32_AUDIO_TASK_PRIORITY="${DREAM_ESP32_AUDIO_TASK_PRIORITY:-19}" \
  -D DREAM_XHE_CODEC="$xhe_codec" \
  -D DREAM_XHE_STATIC_ARENA_BYTES="$xhe_arena_bytes" \
  -D DREAM_ESP32_INTERNAL_ALLOC_MAX="${DREAM_ESP32_INTERNAL_ALLOC_MAX:-4096}" \
  -D DREAM_ESP32_INTERNAL_ALLOC_RESERVE="${DREAM_ESP32_INTERNAL_ALLOC_RESERVE:-98304}" \
  -D DREAM_XHE_ERROR_CONCEALMENT=1 \
  -D DREAM_JOURNALINE_CACHE_BYTES="${DREAM_JOURNALINE_CACHE_BYTES:-131072}" \
  -D DREAM_AGM_FPGA_BOOT="$fpga_boot" \
  -D DREAM_EXTERNAL_FPGA_CONFIGURED="$external_fpga" \
  -D DREAM_FPGA_EQUALIZED_SOURCE="$fpga_equalized" \
  -D DREAM_FPGA_OFDM_SOURCE="$fpga_ofdm" \
  -D DREAM_AGM_FPGA_RBF="$fpga_rbf" \
  -D DREAM_AGM_FPGA_NCONFIG_GPIO="${DREAM_AGM_FPGA_NCONFIG_GPIO:--1}" \
  -D DREAM_AGM_FPGA_NSTATUS_GPIO="${DREAM_AGM_FPGA_NSTATUS_GPIO:--1}" \
  -D DREAM_AGM_FPGA_CONF_DONE_GPIO="${DREAM_AGM_FPGA_CONF_DONE_GPIO:--1}" \
  -D DREAM_AGM_FPGA_DCLK_GPIO="${DREAM_AGM_FPGA_DCLK_GPIO:--1}" \
  -D DREAM_AGM_FPGA_DATA0_GPIO="${DREAM_AGM_FPGA_DATA0_GPIO:--1}" \
  -D DREAM_AGM_FPGA_SPI_CS_GPIO="${DREAM_AGM_FPGA_SPI_CS_GPIO:-9}" \
  -D DREAM_EXTERNAL_FPGA_RESET_GPIO="${DREAM_EXTERNAL_FPGA_RESET_GPIO:--1}" \
  -D DREAM_EXTERNAL_FPGA_LOCK_GPIO="${DREAM_EXTERNAL_FPGA_LOCK_GPIO:--1}" \
  -D DREAM_AGM_FPGA_CLOCK_HZ="${DREAM_AGM_FPGA_CLOCK_HZ:-2000000}" \
  merge-bin -o merged-flash.bin
