#!/bin/sh
set -eu

live_root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
emulator="${ESP_EMU:-$HOME/.local/bin/esp-emu}"
c6_build="${ESP_HOSTED_C6_BUILD:-$live_root/build/latest-c6}"
p4_build="${ESP_HOSTED_P4_BUILD:-$live_root/build/latest-p4-reference}"
batch_size="${ESP_EMU_BATCH_SIZE:-5000}"
network_backend="${ESP_EMU_NET:-user}"
run_dir=$(mktemp -d "${TMPDIR:-/tmp}/hosted-reference.XXXXXX")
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

"$emulator" --chip esp32c6 \
  --firmware "$c6_build/merged-flash.bin" \
  --elf "$c6_build/eh_cp_wifi_sta.elf" \
  --hosted "bridge:slave:$bridge" \
  --net "$network_backend" --wifi-ssid backup --wifi-password mypassword \
  --batch-size "$batch_size" \
  --timeout 300s --log-color never >"$c6_log" 2>&1 &
c6_pid=$!
sleep 2

set -- --chip esp32p4 \
  --firmware "$p4_build/merged-flash.bin" \
  --elf "$p4_build/wifi_sta_mcu_host.elf" \
  --hosted "bridge:host:$bridge" \
  --batch-size "$batch_size" \
  --timeout "${ESP_EMU_TIMEOUT:-120s}" \
  --exit-on "connected to ap SSID:backup" \
  --log-color never
if [ -n "${ESP_EMU_GDB_PORT:-}" ]; then
  set -- "$@" --gdb "$ESP_EMU_GDB_PORT"
fi

if "$emulator" "$@" >"$p4_log" 2>&1; then
  status=0
else
  status=$?
fi

printf '%s\n' "===== upstream C6 reference log ====="
cat "$c6_log"
printf '%s\n' "===== upstream P4 reference log ====="
cat "$p4_log"
if [ "$status" -ne 0 ] ||
   ! grep -Fq "connected to ap SSID:backup" "$p4_log"; then
  echo "upstream ESP-Hosted reference gate failed" >&2
  exit 1
fi
echo "upstream ESP-Hosted reference gate passed"
