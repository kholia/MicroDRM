#!/bin/sh
set -eu

repo_root=$(CDPATH= cd -- "$(dirname -- "$0")/../../.." && pwd)
image="${ESP_IDF_IMAGE:-espressif/idf:release-v6.1}"
build_dir="${ESP_IDF_BUILD_DIR:-build/esp32s3-live-pcm5102-8m}"
sdkconfig="${ESP_SDKCONFIG:-$build_dir/sdkconfig}"

case "$(uname -m)" in
  arm64|aarch64) native_platform=linux/arm64 ;;
  *) native_platform=linux/amd64 ;;
esac
platform="${ESP_IDF_PLATFORM:-$native_platform}"
defaults="${ESP_IDF_SDKCONFIG_DEFAULTS:-sdkconfig.defaults}"

docker run --rm --platform "$platform" \
  -v "$repo_root:/project" \
  -w /project/mcu-pilot/live-pcm5102-s3-firmware \
  -u "$(id -u):$(id -g)" \
  -e HOME=/tmp -e IDF_GIT_SAFE_DIR=/project \
  "$image" \
  flock .idf-build.lock idf.py -B "$build_dir" -D IDF_TARGET=esp32s3 \
  -D SDKCONFIG="$sdkconfig" -D SDKCONFIG_DEFAULTS="$defaults" \
  -D DREAM_FIXED_OFDM=1 -D DREAM_FIXED_TIMESYNC=1 \
  -D DREAM_FIXED_FEC=0 -D DREAM_ESP32_DUAL_CORE_AUDIO=1 \
  -D DREAM_ESP32_AUDIO_STACK_PSRAM=1 \
  -D DREAM_XHE_ERROR_CONCEALMENT=1 \
  -D DREAM_LIVE_SPI_IQ="${DREAM_LIVE_SPI_IQ:-0}" \
  -D DREAM_LIVE_SIGNAL_RATE="${DREAM_LIVE_SIGNAL_RATE:-24000}" \
  -D DREAM_LIVE_IQ_RING_MS="${DREAM_LIVE_IQ_RING_MS:-1500}" \
  -D DREAM_LIVE_PCM_RING_MS="${DREAM_LIVE_PCM_RING_MS:-1500}" \
  -D DREAM_LIVE_SPYSERVER_FREQUENCY="${DREAM_LIVE_SPYSERVER_FREQUENCY:-778000}" \
  merge-bin -o merged-flash.bin
