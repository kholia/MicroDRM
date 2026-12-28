#!/usr/bin/env python3
"""Report the compulsory data traffic of the CH32H417 live RF/audio path.

This is an algorithmic lower-bound model, not a cache or bus-counter result.
Instruction fetches, cache-line fills, write buffering, and arbitration must be
measured on the board with the cycle/deadline and controlled-DMA experiments
documented in README.md.
"""

from dataclasses import dataclass


ADC_SAMPLES_PER_SECOND = 5_000_000
IQ_PAIRS_PER_SECOND = 48_000
PCM_CHANNELS = 2
PCM_FRAMES_PER_SECOND = 48_000
CIC_DECIMATION = 20
FIR_TAPS = 39
CHANNEL_FIR_TAPS = 79
CHANNEL_FIR_STORED_TAPS = CHANNEL_FIR_TAPS // 2 + 1
IQ_RING_PAIRS = 4096
MAX_IQ_PAIRS_PER_ADC_BLOCK = 20
MODE_B_SO3_MSC_CELLS_PER_FRAME = 2337
DRM_FRAME_MILLISECONDS = 400


@dataclass(frozen=True)
class Traffic:
    bank: str
    producer: str
    operation: str
    bytes_per_second: int


def decimal_rate(value: int) -> str:
    return f"{value / 1_000_000:8.3f} MB/s"


def main() -> None:
    cic_samples = ADC_SAMPLES_PER_SECOND // CIC_DECIMATION
    traffic = (
        Traffic("SHARED", "ADC DMA", "write raw ADC", ADC_SAMPLES_PER_SECOND * 2),
        Traffic("SHARED", "V5F", "read raw ADC", ADC_SAMPLES_PER_SECOND * 2),
        Traffic("ITCM", "V5F", "write packed CIC I/Q history", cic_samples * 4),
        Traffic(
            "ITCM", "V5F", "read packed FIR I/Q history",
            IQ_PAIRS_PER_SECOND * FIR_TAPS * 4,
        ),
        Traffic("FLASH", "V5F", "read packed NCO sin/cos", ADC_SAMPLES_PER_SECOND * 4),
        Traffic(
            "FLASH", "V5F", "read shared FIR coefficients",
            IQ_PAIRS_PER_SECOND * FIR_TAPS * 2,
        ),
        Traffic(
            "ITCM", "V5F", "write channel-filter I/Q history",
            IQ_PAIRS_PER_SECOND * 4,
        ),
        Traffic(
            "ITCM", "V5F", "read channel-filter I/Q history",
            IQ_PAIRS_PER_SECOND * CHANNEL_FIR_TAPS * 4,
        ),
        Traffic(
            "FLASH", "V5F", "read symmetric channel coefficients",
            IQ_PAIRS_PER_SECOND * CHANNEL_FIR_STORED_TAPS * 2,
        ),
        Traffic("SHARED", "V5F", "write final I/Q ring", IQ_PAIRS_PER_SECOND * 4),
        Traffic("SHARED", "V5F", "read I/Q ring", IQ_PAIRS_PER_SECOND * 4),
        Traffic(
            "SHARED", "V5F", "write PCM ring",
            PCM_FRAMES_PER_SECOND * PCM_CHANNELS * 2,
        ),
        Traffic(
            "SHARED", "I2S DMA", "read PCM ring",
            PCM_FRAMES_PER_SECOND * PCM_CHANNELS * 2,
        ),
    )

    print("Compulsory live-path data traffic (instruction fetch excluded)")
    print("bank     producer  operation                         rate")
    for item in traffic:
        print(
            f"{item.bank:8} {item.producer:9} {item.operation:33} "
            f"{decimal_rate(item.bytes_per_second)}"
        )

    print("\nTotals by memory bank")
    for bank in ("SHARED", "ITCM", "FLASH"):
        total = sum(t.bytes_per_second for t in traffic if t.bank == bank)
        print(f"{bank:8} {decimal_rate(total)}")

    fir_loads = IQ_PAIRS_PER_SECOND * FIR_TAPS
    legacy_staging = IQ_PAIRS_PER_SECOND * 4 * 2
    wrap_fraction_numerator = MAX_IQ_PAIRS_PER_ADC_BLOCK
    wrap_fraction_denominator = IQ_RING_PAIRS
    residual_staging_upper = (
        legacy_staging * wrap_fraction_numerator // wrap_fraction_denominator
    )
    print("\nEliminated implementation traffic")
    print(
        "paired I/Q FIR coefficient reads: "
        f"{decimal_rate(IQ_PAIRS_PER_SECOND * FIR_TAPS * 2)}"
    )
    print(
        "direct-to-ring I/Q staging traffic: "
        f">= {decimal_rate(legacy_staging - residual_staging_upper)} "
        f"(wrap fallback <= {residual_staging_upper / 1000:.3f} kB/s)"
    )
    print(
        "packed FIR history load instructions: "
        f"{fir_loads / 1_000_000:.3f} M/s removed; "
        f"{fir_loads / 1_000_000:.3f} M/s remain"
    )
    msc_fifo = (
        MODE_B_SO3_MSC_CELLS_PER_FRAME
        * 1000
        * 3
        * 2
        // DRM_FRAME_MILLISECONDS
    )
    print(
        "fused Mode-B/SO_3 MSC full-frame FIFO: "
        f"{decimal_rate(msc_fifo)} removed before the boundary-tail fallback"
    )


if __name__ == "__main__":
    main()
