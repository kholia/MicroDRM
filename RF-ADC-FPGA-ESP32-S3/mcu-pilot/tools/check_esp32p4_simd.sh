#!/bin/sh
set -eu

repo_root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
build_dir="${ESP_IDF_BUILD_DIR:-build/esp32p4-idf-v6.1}"
project_dir="${ESP_IDF_PROJECT_DIR:-mcu-pilot}"
app_name="${ESP_IDF_APP_NAME:-dream_mcu_pilot}"
expect_simd_fft="${DREAM_EXPECT_SIMD_FFT:-0}"
expect_fft_rev1_repair="${DREAM_EXPECT_P4_FFT_REV1_REPAIR:-0}"
expect_simd_fec="${DREAM_EXPECT_SIMD_FEC:-1}"
build_path="$repo_root/$project_dir/$build_dir"
elf="$build_path/$app_name.elf"
map="$build_path/$app_name.map"
fixed_object="$build_path/esp-idf/dream_fixed/CMakeFiles/__idf_dream_fixed.dir/dream_fixed.c.obj"

if [ ! -f "$elf" ] || [ ! -f "$map" ] || [ ! -f "$fixed_object" ]; then
  echo "production firmware is missing; build it first: $elf" >&2
  exit 1
fi

tool_root="${IDF_TOOLS_PATH:-$HOME/.espressif}/tools/riscv32-esp-elf"
objdump=$(command -v riscv32-esp-elf-objdump || true)
if [ -z "$objdump" ] && [ -d "$tool_root" ]; then
  objdump=$(find "$tool_root" -type f -name riscv32-esp-elf-objdump | sort | tail -1)
fi
if [ -z "$objdump" ] && command -v docker >/dev/null 2>&1; then
  exec docker run --rm \
    -v "$repo_root:/project:ro" -u "$(id -u):$(id -g)" -e HOME=/tmp \
    -e ESP_IDF_PROJECT_DIR="$project_dir" -e ESP_IDF_BUILD_DIR="$build_dir" \
    -e ESP_IDF_APP_NAME="$app_name" -e DREAM_EXPECT_SIMD_FFT="$expect_simd_fft" \
    -e DREAM_EXPECT_P4_FFT_REV1_REPAIR="$expect_fft_rev1_repair" \
    -e DREAM_EXPECT_SIMD_FEC="$expect_simd_fec" \
    "${ESP_IDF_IMAGE:-espressif/idf:release-v6.1}" \
    /project/mcu-pilot/tools/check_esp32p4_simd.sh
fi
if [ -z "$objdump" ]; then
  echo "riscv32-esp-elf-objdump was not found on PATH or under $tool_root" >&2
  exit 1
fi

dump_file=$(mktemp "${TMPDIR:-/tmp}/dream-p4-disassembly.XXXXXX")
reloc_file=$(mktemp "${TMPDIR:-/tmp}/dream-p4-relocations.XXXXXX")
trap 'rm -f "$dump_file" "$reloc_file"' EXIT HUP INT TERM
"$objdump" -d "$elf" >"$dump_file"
"$objdump" -dr "$fixed_object" >"$reloc_file"
fir_calls=$(grep -c 'R_RISCV_CALL_PLT.*p4_fird_s16_guarded' "$reloc_file" || true)

if ! grep -Fq '<dsps_fird_s16_arp4>:' "$dump_file" ||
   ! grep -Eq '<p4_fird_s16_guarded(\.isra\.[0-9]+)?>:' "$dump_file" ||
   ! grep -Fq 'esp.vld.128.ip' "$dump_file" ||
   ! grep -Fq 'esp.vmulas.s16.xacc' "$dump_file" ||
   ! grep -Fq 'dream_fixed.c.obj) (dsps_fird_s16_arp4)' "$map" ||
   ! grep -Eq 'R_RISCV_CALL_PLT.*xPortEnterCriticalTimeout' "$reloc_file" ||
   ! grep -Eq 'R_RISCV_CALL_PLT.*vPortExitCriticalMultiCore' "$reloc_file" ||
   [ "$fir_calls" -lt 6 ]; then
  echo "ESP32-P4 SIMD gate failed: guarded optimized FIR is not linked/called" >&2
  exit 1
fi

if [ "$expect_simd_fft" = 1 ]; then
  if ! grep -Fq '<dsps_fft2r_sc16_arp4_>:' "$dump_file" ||
     ! grep -Fq '<p4_fft2r_sc16_guarded>:' "$dump_file"; then
    echo "ESP32-P4 SIMD gate failed: guarded optimized FFT was requested but is not linked" >&2
    exit 1
  fi
fi

if [ "$expect_fft_rev1_repair" = 1 ] &&
   ! grep -Fq '<fft_radix2_repair_rev1_final_vector>:' "$dump_file"; then
  echo "ESP32-P4 SIMD gate failed: rev-1 FFT tail repair was requested but is not linked" >&2
  exit 1
fi

if [ "$expect_simd_fec" = 1 ]; then
  if ! grep -Fq '<dream_viterbi_p4_update_u16>:' "$dump_file" ||
     ! grep -Fq 'esp.vcmp.lt.u16' "$dump_file" ||
     ! grep -Fq 'esp.vmin.u16' "$dump_file" ||
     ! grep -Fq 'esp.vzip.16' "$dump_file" ||
     ! grep -Fq 'esp.vunzip.8' "$dump_file" ||
     ! grep -Fq 'libdream_rx.a(dream_viterbi_p4.S.obj)' "$map"; then
    echo "ESP32-P4 SIMD gate failed: PIE Viterbi kernel is not linked/called" >&2
    exit 1
  fi
fi

if [ "$expect_simd_fft" = 1 ]; then
  if [ "$expect_fft_rev1_repair" = 1 ]; then
    echo "PASS: $app_name contains guarded P4 PIE/SIMD Q15 FIR/FFT, rev-1 tail repair, and Viterbi kernels ($fir_calls FIR call sites)"
  else
    echo "PASS: $app_name contains guarded P4 PIE/SIMD Q15 FIR/FFT and Viterbi kernels ($fir_calls FIR call sites)"
  fi
else
  echo "PASS: $app_name contains guarded P4 PIE/SIMD Q15 FIR and Viterbi kernels ($fir_calls FIR call sites); OFDM FFT profile is scalar"
fi
