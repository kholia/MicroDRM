#!/bin/sh
set -eu

live_root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
emulator="${ESP_EMU:-$HOME/.local/bin/esp-emu}"
c6_build="$live_root/build/c6"
p4_build="$live_root/build/p4"
wifi_ssid="${ESP_EMU_WIFI_SSID:-backup}"
wifi_password="${ESP_EMU_WIFI_PASSWORD:-mypassword}"
batch_size="${ESP_EMU_BATCH_SIZE:-100000}"
run_dir=$(mktemp -d "${TMPDIR:-/tmp}/dream-hosted.XXXXXX")
bridge="$run_dir/hosted.sock"
c6_log="$run_dir/c6.log"
p4_log="$run_dir/p4.log"
c6_pid=

cleanup() {
  if [ -n "$c6_pid" ]; then
    kill "$c6_pid" 2>/dev/null || true
    wait "$c6_pid" 2>/dev/null || true
  fi
  rm -f "$bridge" "$c6_log" "$p4_log"
  rmdir "$run_dir" 2>/dev/null || true
}
trap cleanup EXIT HUP INT TERM

if [ "${SKIP_BUILD:-0}" != 1 ]; then
  "$live_root/tools/build_docker.sh"
fi
for artifact in \
  "$c6_build/merged-flash.bin" "$c6_build/network_adapter.elf" \
  "$p4_build/merged-flash.bin" "$p4_build/dream_live_emulator.elf"; do
  if [ ! -f "$artifact" ]; then
    echo "missing emulator artifact: $artifact" >&2
    exit 1
  fi
done

"$emulator" --chip esp32c6 \
  --firmware "$c6_build/merged-flash.bin" \
  --elf "$c6_build/network_adapter.elf" \
  --hosted "bridge:slave:$bridge" \
  --net user \
  --wifi-ssid "$wifi_ssid" \
  --wifi-password "$wifi_password" \
  --batch-size "$batch_size" \
  --timeout "${ESP_EMU_C6_TIMEOUT:-600s}" \
  --log-color never >"$c6_log" 2>&1 &
c6_pid=$!
sleep 2

if "$emulator" --chip esp32p4 \
  --firmware "$p4_build/merged-flash.bin" \
  --elf "$p4_build/dream_live_emulator.elf" \
  --hosted "bridge:host:$bridge" \
  --batch-size "$batch_size" \
  --timeout "${ESP_EMU_TIMEOUT:-90s}" \
  --exit-on "live emulator verdict=" \
  --log-color never >"$p4_log" 2>&1; then
  p4_status=0
else
  p4_status=$?
fi

printf '%s\n' "===== ESP32-C6 / ESP-Hosted log ====="
cat "$c6_log"
printf '%s\n' "===== ESP32-P4 / Dream live log ====="
cat "$p4_log"
if [ "$p4_status" -ne 0 ] ||
   ! grep -Fq "Wi-Fi gate passed: SSID=$wifi_ssid" "$p4_log" ||
   ! grep -Fq "live IQ gate passed" "$p4_log" ||
   ! grep -Fq "live emulator verdict=NETWORK_PASS" "$p4_log"; then
  echo "dual-emulator live IQ gate failed" >&2
  exit 1
fi
