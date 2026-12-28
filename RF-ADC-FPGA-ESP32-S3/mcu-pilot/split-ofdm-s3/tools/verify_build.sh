#!/bin/sh
set -eu

repo_root=$(CDPATH= cd -- "$(dirname -- "$0")/../../.." && pwd)
build_dir="${ESP_IDF_BUILD_DIR:-build/esp32s3-split-ofdm-static-8m}"
case "$build_dir" in
  /*) ;;
  *) build_dir="$repo_root/mcu-pilot/split-ofdm-s3/$build_dir" ;;
esac
cache="$build_dir/CMakeCache.txt"
config="$build_dir/sdkconfig"
image="$build_dir/dream_split_ofdm_s3.bin"
map="$build_dir/dream_split_ofdm_s3.map"

require_cache() {
  if ! grep -Eq "^$1$" "$cache"; then
    echo "split profile check failed: expected $1 in $cache" >&2
    exit 1
  fi
}

test -f "$cache" && test -f "$config" && test -s "$image" &&
  test -s "$map" || {
  echo "split build is incomplete: $build_dir" >&2
  exit 1
}
require_cache 'IDF_TARGET:STRING=esp32s3'
require_cache 'DREAM_FIXED_OFDM:BOOL=(0|OFF|FALSE|NO)'
require_cache 'DREAM_FIXED_TIMESYNC:BOOL=(0|OFF|FALSE|NO)'
require_cache 'DREAM_FIXED_FEC:BOOL=(0|OFF|FALSE|NO)'
require_cache 'DREAM_ESP32_FAST_MATH:BOOL=(1|ON|TRUE|YES)'
require_cache 'DREAM_ESP32_DUAL_CORE_AUDIO:BOOL=(1|ON|TRUE|YES)'
require_cache 'DREAM_ESP32_AUDIO_STACK_PSRAM:BOOL=(0|OFF|FALSE|NO)'
require_cache 'DREAM_ESP32_AUDIO_JOB_QUEUE_DEPTH:STRING=8'
require_cache 'DREAM_ESP32_AUDIO_RESULT_QUEUE_DEPTH:STRING=8'
require_cache 'DREAM_ESP32_AUDIO_TASK_PRIORITY:STRING=19'
codec=$(sed -n 's/^DREAM_XHE_CODEC:STRING=//p' "$cache")
case "$codec" in
  fdk)
    require_cache 'DREAM_XHE_STATIC_ARENA_BYTES:STRING=0'
    grep -q 'aacDecoder_DecodeFrame' "$map" || {
      echo "split profile check failed: FDK decoder is not linked" >&2
      exit 1
    }
    if grep -q 'xheaac_decoder\.c\.obj' "$map"; then
      echo "split profile check failed: libxaac decoder was linked into FDK image" >&2
      exit 1
    fi
    codec_summary="receiver-only fixed-point FDK xHE-AAC"
    ;;
  libxaac)
    require_cache 'DREAM_XHE_STATIC_ARENA_BYTES:STRING=3735552'
    grep -q 'xhe_decoder_create' "$map" || {
      echo "split profile check failed: libxaac decoder is not linked" >&2
      exit 1
    }
    codec_summary="libxaac with 0x390000-byte static arena"
    ;;
  *)
    echo "split profile check failed: unsupported DREAM_XHE_CODEC=$codec" >&2
    exit 1
    ;;
esac
require_cache 'DREAM_ESP32_INTERNAL_ALLOC_MAX:STRING=4096'
require_cache 'DREAM_ESP32_INTERNAL_ALLOC_RESERVE:STRING=98304'
require_cache 'DREAM_JOURNALINE_CACHE_BYTES:STRING=131072'
grep -q '^CONFIG_ESPTOOLPY_FLASHSIZE_8MB=y$' "$config"
grep -q '^CONFIG_DREAM_PCM_RING_MS=2000$' "$config"
prefill_ms=$(sed -n 's/^CONFIG_DREAM_AUDIO_PREFILL_MS=//p' "$config")
case "$prefill_ms" in
  ''|*[!0-9]*)
    echo "split profile check failed: invalid CONFIG_DREAM_AUDIO_PREFILL_MS=$prefill_ms" >&2
    exit 1
    ;;
esac
if [ "$prefill_ms" -lt 1000 ] || [ "$prefill_ms" -gt 3000 ]; then
  echo "split profile check failed: PCM prefill must be 1000..3000 ms, got $prefill_ms" >&2
  exit 1
fi
grep -q '^CONFIG_DREAM_SPLIT_EQUALIZED=y$' "$config"
grep -q '^CONFIG_DREAM_PCM_TASK_CORE=0$' "$config"
grep -q '^CONFIG_DSP_OPTIMIZED=y$' "$config"
grep -q '^CONFIG_SPIRAM_ALLOW_BSS_SEG_EXTERNAL_MEMORY=y$' "$config"
fpga_boot=$(sed -n 's/^DREAM_AGM_FPGA_BOOT:BOOL=//p' "$cache")
external_fpga=$(sed -n 's/^DREAM_EXTERNAL_FPGA_CONFIGURED:BOOL=//p' "$cache")
fpga_equalized=$(sed -n 's/^DREAM_FPGA_EQUALIZED_SOURCE:BOOL=//p' "$cache")
fpga_ofdm=$(sed -n 's/^DREAM_FPGA_OFDM_SOURCE:BOOL=//p' "$cache")
case "$fpga_boot" in
  1|ON|TRUE|YES)
    require_cache 'DREAM_AGM_FPGA_CLOCK_HZ:STRING=[1-9][0-9]*'
    for signal in NCONFIG NSTATUS CONF_DONE DCLK DATA0; do
      require_cache "DREAM_AGM_FPGA_${signal}_GPIO:STRING=([0-9]|[1-3][0-9]|4[0-8])"
    done
    grep -q 'agm_fpga_program_at_boot' "$map" || {
      echo "split profile check failed: AGM boot loader is not linked" >&2
      exit 1
    }
    grep -q '_binary_agm_fpga_image_rbf_start' "$map" || {
      echo "split profile check failed: AGM slave RBF is not embedded" >&2
      exit 1
    }
    fpga_summary=", fail-closed AGM passive-serial boot"
    ;;
  0|OFF|FALSE|NO)
    fpga_summary=""
    ;;
  *)
    echo "split profile check failed: invalid DREAM_AGM_FPGA_BOOT=$fpga_boot" >&2
    exit 1
    ;;
esac
case "$external_fpga" in
  1|ON|TRUE|YES)
    case "$fpga_boot" in
      0|OFF|FALSE|NO) ;;
      *) echo "split profile check failed: two FPGA boot modes selected" >&2; exit 1 ;;
    esac
    require_cache 'DREAM_EXTERNAL_FPGA_RESET_GPIO:STRING=([0-9]|[1-3][0-9]|4[0-8])'
    require_cache 'DREAM_EXTERNAL_FPGA_LOCK_GPIO:STRING=([0-9]|[1-3][0-9]|4[0-8])'
    grep -q 'external_fpga_prepare' "$map" || {
      echo "split profile check failed: external FPGA control is not linked" >&2
      exit 1
    }
    fpga_summary=", JTAG-configured external FPGA lock/reset gate"
    ;;
  0|OFF|FALSE|NO) ;;
  *) echo "split profile check failed: invalid DREAM_EXTERNAL_FPGA_CONFIGURED=$external_fpga" >&2; exit 1 ;;
esac
case "$fpga_equalized:$fpga_ofdm" in
  1:1|ON:ON|TRUE:TRUE|YES:YES)
    echo "split profile check failed: DEQ1 and DFT1 physical sources are mutually exclusive" >&2
    exit 1
    ;;
  0:1|OFF:ON|FALSE:TRUE|NO:YES)
    case "$fpga_boot:$external_fpga" in
      1:0|ON:OFF|TRUE:FALSE|YES:NO|0:1|OFF:ON|FALSE:TRUE|NO:YES) ;;
      *) echo "split profile check failed: physical DFT1 requires exactly one FPGA boot mode" >&2; exit 1 ;;
    esac
    require_cache 'DREAM_AGM_FPGA_DCLK_GPIO:STRING=([0-9]|[1-3][0-9]|4[0-8])'
    require_cache 'DREAM_AGM_FPGA_DATA0_GPIO:STRING=([0-9]|[1-3][0-9]|4[0-8])'
    require_cache 'DREAM_AGM_FPGA_SPI_CS_GPIO:STRING=([0-9]|[1-3][0-9]|4[0-8])'
    grep -q 'fpga_ofdm_source' "$map" || {
      echo "split profile check failed: physical DFT1 source is not linked" >&2
      exit 1
    }
    source_summary="physical CRC-protected FPGA DFT1 endpoint"
    deploy_note=""
    ;;
  1:0|ON:OFF|TRUE:FALSE|YES:NO)
    case "$fpga_boot:$external_fpga" in
      1:0|ON:OFF|TRUE:FALSE|YES:NO|0:1|OFF:ON|FALSE:TRUE|NO:YES) ;;
      *) echo "split profile check failed: physical DEQ1 requires exactly one FPGA boot mode" >&2; exit 1 ;;
    esac
    require_cache 'DREAM_AGM_FPGA_DCLK_GPIO:STRING=([0-9]|[1-3][0-9]|4[0-8])'
    require_cache 'DREAM_AGM_FPGA_DATA0_GPIO:STRING=([0-9]|[1-3][0-9]|4[0-8])'
    require_cache 'DREAM_AGM_FPGA_SPI_CS_GPIO:STRING=([0-9]|[1-3][0-9]|4[0-8])'
    grep -q 'fpga_equalized_source' "$map" || {
      echo "split profile check failed: physical DEQ1 source is not linked" >&2
      exit 1
    }
    source_summary="physical CRC-protected FPGA DEQ1 endpoint-compile"
    deploy_note="NOTE: physical endpoint passed compilation; do not flash it until the embedded RBF is the autonomous ADC-to-DEQ1 image"
    ;;
  0:0|OFF:OFF|FALSE:FALSE|NO:NO)
    source_summary="host-equalized TCP input"
    deploy_note=""
    ;;
  *)
    echo "split profile check failed: invalid physical source selection DEQ1=$fpga_equalized DFT1=$fpga_ofdm" >&2
    exit 1
    ;;
esac
bytes=$(wc -c < "$image" | tr -d ' ')
if [ "$bytes" -ge $((7 * 1024 * 1024)) ]; then
  echo "split application image unexpectedly large: $bytes bytes" >&2
  exit 1
fi
echo "PASS: ESP32-S3 $source_summary profile, MCU demap/FEC/$codec_summary, core-0 PCM DMA, static PCM PSRAM ring, ${prefill_ms}-ms prefill, priority-19 internal xHE worker and static 8x audio queues$fpga_summary"
echo "PASS: application image $bytes bytes"
if [ -n "$deploy_note" ]; then
  echo "$deploy_note"
fi
