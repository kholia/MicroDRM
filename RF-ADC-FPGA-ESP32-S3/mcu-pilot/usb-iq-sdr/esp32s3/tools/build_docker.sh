#!/bin/sh
set -eu
repo_root=$(CDPATH= cd -- "$(dirname -- "$0")/../../../.." && pwd)
image="${ESP_IDF_IMAGE:-espressif/idf:release-v6.1}"
case "$(uname -m)" in
  arm64|aarch64) native_platform=linux/arm64 ;;
  *) native_platform=linux/amd64 ;;
esac
platform="${ESP_IDF_PLATFORM:-$native_platform}"
docker_context="${ESP_DOCKER_CONTEXT:-default}"
build_dir="${ESP_IDF_BUILD_DIR:-build/esp32s3-usb-iq}"
sdkconfig_defaults="${ESP_IDF_SDKCONFIG_DEFAULTS:-sdkconfig.defaults}"

docker --context "$docker_context" run --rm --platform "$platform" \
  -v "$repo_root:/project" \
  -w /project/mcu-pilot/usb-iq-sdr/esp32s3 \
  -u "$(id -u):$(id -g)" \
  -e HOME=/tmp -e IDF_GIT_SAFE_DIR=/project \
  "$image" sh -c '
    # Key generated configuration by the contents of all defaults files. A
    # defaults change gets a fresh sdkconfig, while unchanged builds remain
    # incremental and never inherit choices from an older firmware variant.
    defaults_fingerprint=$(printf "%s" "$2" | tr ";" "\n" | \
      xargs sha256sum | sha256sum | cut -d" " -f1)
    generated_sdkconfig="$1/sdkconfig.$defaults_fingerprint"
    idf.py -B "$1" -D IDF_TARGET=esp32s3 \
      -D SDKCONFIG="$generated_sdkconfig" -D SDKCONFIG_DEFAULTS="$2" \
      merge-bin -o merged-flash.bin
  ' sh "$build_dir" "$sdkconfig_defaults"
