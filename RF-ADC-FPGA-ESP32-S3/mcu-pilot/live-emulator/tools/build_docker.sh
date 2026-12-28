#!/bin/sh
set -eu

repo_root=$(CDPATH= cd -- "$(dirname -- "$0")/../../.." && pwd)
live_root="$repo_root/mcu-pilot/live-emulator"
hosted_source="$live_root/build/esp-hosted-mcu"
image="${ESP_IDF_IMAGE:-espressif/idf:v6.0}"
case "$(uname -m)" in
  arm64|aarch64) native_platform=linux/arm64 ;;
  *) native_platform=linux/amd64 ;;
esac
platform="${ESP_IDF_PLATFORM:-$native_platform}"

if [ ! -d "$hosted_source/slave" ]; then
  "$live_root/tools/prepare_hosted_source.sh"
fi

docker run --rm --platform "$platform" \
  -v "$repo_root:/project" \
  -w /project/mcu-pilot/live-emulator/build/esp-hosted-mcu/slave \
  -u "$(id -u):$(id -g)" -e HOME=/tmp -e IDF_GIT_SAFE_DIR=/project \
  "$image" \
  idf.py -B /project/mcu-pilot/live-emulator/build/c6 \
  -D IDF_TARGET=esp32c6 merge-bin -o merged-flash.bin

# Materialize managed components first, then apply the small Hosted readiness
# ordering fix reproducibly. It is checked against the pinned source.
docker run --rm --platform "$platform" \
  -v "$repo_root:/project" \
  -w /project/mcu-pilot/live-emulator/p4 \
  -u "$(id -u):$(id -g)" -e HOME=/tmp -e IDF_GIT_SAFE_DIR=/project \
  "$image" \
  idf.py -B /project/mcu-pilot/live-emulator/build/p4 \
  -D IDF_TARGET=esp32p4 reconfigure

hosted_patch="$live_root/patches/esp-hosted-2.12.12-transport-ready.patch"
if patch -d "$repo_root" -p1 --forward --dry-run < "$hosted_patch" 2>/dev/null; then
  patch -d "$repo_root" -p1 --forward < "$hosted_patch"
elif ! patch -d "$repo_root" -p1 --reverse --force --dry-run < "$hosted_patch" 2>/dev/null; then
  echo "ESP-Hosted source does not match the pinned readiness patch" >&2
  exit 1
fi

docker run --rm --platform "$platform" \
  -v "$repo_root:/project" \
  -w /project/mcu-pilot/live-emulator/p4 \
  -u "$(id -u):$(id -g)" -e HOME=/tmp -e IDF_GIT_SAFE_DIR=/project \
  "$image" \
  idf.py -B /project/mcu-pilot/live-emulator/build/p4 \
  -D IDF_TARGET=esp32p4 merge-bin -o merged-flash.bin
