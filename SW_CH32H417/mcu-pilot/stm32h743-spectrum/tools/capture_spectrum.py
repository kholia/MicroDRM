#!/usr/bin/env python3
"""Capture STM32H743 PA0 snapshots and render spectrum + waterfall PNG."""

from __future__ import annotations

import argparse
import cmath
import json
import math
import struct
import sys
import time
import zlib
from dataclasses import asdict, dataclass
from pathlib import Path

try:
    import matplotlib.pyplot as plt
    import numpy as np
except ImportError:
    plt = None
    np = None


MAGIC = b"H7SPEC1\0"
HEADER = struct.Struct("<8s14I")
ADC_FULL_SCALE_AMPLITUDE = 2048.0


@dataclass(frozen=True)
class Metadata:
    sequence: int
    sample_rate_hz: int
    sample_count: int
    adc_bits: int
    minimum_code: int
    maximum_code: int
    mean_code: int
    near_rail_samples: int
    capture_cycles: int
    payload_crc32: int
    flags: int
    core_clock_hz: int = 0


class FramedSerial:
    def __init__(self, serial_port, timeout: float):
        self.port = serial_port
        self.timeout = timeout
        self.buffer = bytearray()

    def _fill(self, count: int, deadline: float) -> None:
        while len(self.buffer) < count:
            if time.monotonic() >= deadline:
                raise TimeoutError(f"timed out with {len(self.buffer)}/{count} bytes")
            chunk = self.port.read(max(1, min(4096, count - len(self.buffer))))
            if chunk:
                self.buffer.extend(chunk)

    def read_exact(self, count: int, deadline: float) -> bytes:
        self._fill(count, deadline)
        result = bytes(self.buffer[:count])
        del self.buffer[:count]
        return result

    def sync_magic(self, deadline: float) -> None:
        while True:
            found = self.buffer.find(MAGIC)
            if found >= 0:
                del self.buffer[: found + len(MAGIC)]
                return
            if len(self.buffer) > len(MAGIC) - 1:
                del self.buffer[: -(len(MAGIC) - 1)]
            if time.monotonic() >= deadline:
                preview = bytes(self.buffer).decode("ascii", "replace")
                raise TimeoutError(f"frame magic not received; trailing data={preview!r}")
            chunk = self.port.read(4096)
            if chunk:
                self.buffer.extend(chunk)

    def capture(self) -> tuple[Metadata, np.ndarray]:
        self.port.write(b"c")
        self.port.flush()
        deadline = time.monotonic() + self.timeout
        self.sync_magic(deadline)
        remainder = self.read_exact(HEADER.size - len(MAGIC), deadline)
        unpacked = HEADER.unpack(MAGIC + remainder)
        (
            _magic,
            header_bytes,
            version,
            sequence,
            sample_rate_hz,
            sample_count,
            adc_bits,
            minimum_code,
            maximum_code,
            mean_code,
            near_rail_samples,
            capture_cycles,
            payload_crc32,
            flags,
            core_clock_hz,
        ) = unpacked
        if header_bytes != HEADER.size or version != 1:
            raise RuntimeError(
                f"unsupported frame header: bytes={header_bytes}, version={version}"
            )
        if sample_count > 65535 or adc_bits != 12:
            raise RuntimeError(
                f"implausible frame: samples={sample_count}, ADC bits={adc_bits}"
            )
        payload = self.read_exact(sample_count * 2, deadline)
        actual_crc = zlib.crc32(payload) & 0xFFFFFFFF
        if actual_crc != payload_crc32:
            raise RuntimeError(
                f"payload CRC mismatch: got {actual_crc:08x}, expected {payload_crc32:08x}"
            )
        if flags:
            raise RuntimeError(f"MCU capture failed, flags=0x{flags:08x}")
        metadata = Metadata(
            sequence,
            sample_rate_hz,
            sample_count,
            adc_bits,
            minimum_code,
            maximum_code,
            mean_code,
            near_rail_samples,
            capture_cycles,
            payload_crc32,
            flags,
            core_clock_hz,
        )
        return metadata, np.frombuffer(payload, dtype="<u2").copy()


def power_spectrum(raw: np.ndarray, fft_size: int) -> np.ndarray:
    if fft_size > raw.size:
        raise ValueError(f"FFT size {fft_size} exceeds capture size {raw.size}")
    if fft_size & (fft_size - 1):
        raise ValueError("FFT size must be a power of two")
    window = np.hanning(fft_size)
    normalization = 2.0 / (ADC_FULL_SCALE_AMPLITUDE * window.sum())
    step = max(1, fft_size // 2)
    accumulated = np.zeros(fft_size // 2 + 1, dtype=np.float64)
    segments = 0
    centered = raw.astype(np.float64) - float(np.mean(raw))
    for start in range(0, raw.size - fft_size + 1, step):
        transformed = np.fft.rfft(centered[start : start + fft_size] * window)
        accumulated += np.abs(transformed * normalization) ** 2
        segments += 1
    if not segments:
        raise ValueError("capture does not contain one complete FFT")
    accumulated /= segments
    # DC and Nyquist do not have mirrored negative-frequency partners.
    accumulated[0] *= 0.25
    accumulated[-1] *= 0.25
    return accumulated


def moving_average(values: np.ndarray, bins: int) -> np.ndarray:
    bins = max(1, bins | 1)
    if bins == 1:
        return values.copy()
    kernel = np.ones(bins, dtype=np.float64) / bins
    return np.convolve(values, kernel, mode="same")


def render(
    metadata: list[Metadata],
    captures: np.ndarray,
    output: Path,
    fft_size: int,
    minimum_khz: float,
    maximum_khz: float,
    smooth_hz: float,
    floor_db: float,
    ceiling_db: float,
    csv_output: Path | None,
    title: str = "STM32H743 direct-RF PA0 spectrum",
) -> None:
    rates = {item.sample_rate_hz for item in metadata}
    if len(rates) != 1:
        raise ValueError(f"captures have different sample rates: {sorted(rates)}")
    sample_rate = rates.pop()
    spectra = np.vstack([power_spectrum(row, fft_size) for row in captures])
    average_power = spectra.mean(axis=0)
    bin_hz = sample_rate / fft_size
    # Match the Android display's centered moving-power window. At least one
    # bin on either side is retained even when the requested envelope is
    # narrower than this capture's frequency resolution.
    smoothing_half_bins = max(1, int(round(0.5 * smooth_hz / bin_hz)))
    smoothing_bins = 2 * smoothing_half_bins + 1
    detail_db = 10.0 * np.log10(np.maximum(average_power, 1.0e-15))
    envelope_db = 10.0 * np.log10(
        np.maximum(moving_average(average_power, smoothing_bins), 1.0e-15)
    )
    waterfall_db = 10.0 * np.log10(np.maximum(spectra, 1.0e-15))
    frequencies_khz = np.fft.rfftfreq(fft_size, 1.0 / sample_rate) / 1000.0
    nyquist_khz = sample_rate / 2000.0
    if maximum_khz <= 0:
        maximum_khz = nyquist_khz
    minimum_khz = max(0.0, minimum_khz)
    maximum_khz = min(nyquist_khz, maximum_khz)
    if minimum_khz >= maximum_khz:
        raise ValueError("invalid displayed frequency range")
    selected = (frequencies_khz >= minimum_khz) & (
        frequencies_khz <= maximum_khz
    )
    peak_local = np.argmax(detail_db[selected])
    peak_bin = np.flatnonzero(selected)[peak_local]

    plt.style.use("dark_background")
    figure, (spectrum_axis, waterfall_axis) = plt.subplots(
        2,
        1,
        figsize=(14, 8),
        dpi=150,
        sharex=True,
        gridspec_kw={"height_ratios": [2.1, 1.0]},
        constrained_layout=True,
    )
    figure.patch.set_facecolor("#07131b")
    for axis in (spectrum_axis, waterfall_axis):
        axis.set_facecolor("#07131b")

    spectrum_axis.plot(
        frequencies_khz[selected],
        detail_db[selected],
        color="#65d8ff",
        linewidth=0.65,
        alpha=0.48,
        label="FFT detail",
    )
    spectrum_axis.plot(
        frequencies_khz[selected],
        envelope_db[selected],
        color="#ffd166",
        linewidth=1.35,
        label=f"{max(1, smoothing_bins) * bin_hz:.0f} Hz envelope",
    )
    spectrum_axis.fill_between(
        frequencies_khz[selected], floor_db, envelope_db[selected],
        color="#167d99", alpha=0.18
    )
    spectrum_axis.set_ylim(floor_db, ceiling_db)
    spectrum_axis.set_ylabel("Power (dBFS)")
    spectrum_axis.grid(color="#49606d", alpha=0.25, linewidth=0.6)
    spectrum_axis.legend(loc="lower right")

    markers = ((778.0, "778 kHz USB tune"), (783.0, "783 kHz DRM"),
               (792.0, "792 kHz AM"))
    for frequency, label in markers:
        if minimum_khz <= frequency <= maximum_khz:
            spectrum_axis.axvline(
                frequency, color="#ef476f" if frequency == 783.0 else "#9b8cff",
                linestyle="--", linewidth=0.8, alpha=0.75
            )
            spectrum_axis.text(
                frequency + 0.5, ceiling_db - 4.0, label,
                rotation=90, va="top", fontsize=8, alpha=0.88
            )

    minimum = min(item.minimum_code for item in metadata)
    maximum = max(item.maximum_code for item in metadata)
    mean = float(np.mean([item.mean_code for item in metadata]))
    rails = sum(item.near_rail_samples for item in metadata)
    capture_ms = metadata[0].sample_count * 1000.0 / sample_rate
    spectrum_axis.set_title(
        f"{title}\n"
        f"{sample_rate / 1e6:g} Msps · {fft_size:,}-point Hann FFT · "
        f"{len(metadata)} captures · {bin_hz:.1f} Hz/bin · "
        f"peak {frequencies_khz[peak_bin]:.3f} kHz at {detail_db[peak_bin]:.1f} dBFS",
        loc="left",
    )
    spectrum_axis.text(
        0.995,
        0.97,
        f"ADC {minimum}…{maximum}, mean {mean:.1f}\n"
        f"{minimum * 3.3 / 4095:.3f}…{maximum * 3.3 / 4095:.3f} V, "
        f"near-rail {rails}\nsnapshot window {capture_ms:.3f} ms",
        transform=spectrum_axis.transAxes,
        ha="right",
        va="top",
        fontsize=9,
        color="#b8c9d1",
    )

    visible_waterfall = waterfall_db[:, selected]
    waterfall_axis.imshow(
        visible_waterfall,
        aspect="auto",
        interpolation="nearest",
        origin="upper",
        extent=(minimum_khz, maximum_khz, len(metadata), 0),
        cmap="turbo",
        vmin=floor_db,
        vmax=ceiling_db,
    )
    waterfall_axis.set_ylabel("Capture")
    waterfall_axis.set_xlabel("Direct-sampled RF frequency (kHz)")
    waterfall_axis.set_xlim(minimum_khz, maximum_khz)
    output.parent.mkdir(parents=True, exist_ok=True)
    figure.savefig(output, facecolor=figure.get_facecolor())
    plt.close(figure)

    if csv_output is not None:
        csv_output.parent.mkdir(parents=True, exist_ok=True)
        np.savetxt(
            csv_output,
            np.column_stack(
                (frequencies_khz[selected], detail_db[selected], envelope_db[selected])
            ),
            delimiter=",",
            header="frequency_khz,detail_dbfs,envelope_dbfs",
            comments="",
            fmt="%.8g",
        )


def parse_arguments() -> argparse.Namespace:
    parser = argparse.ArgumentParser(description=__doc__)
    source = parser.add_mutually_exclusive_group(required=True)
    source.add_argument("--port", help="CDC device, for example /dev/ttyACM0")
    source.add_argument("--input-npz", type=Path, help="render a saved capture")
    source.add_argument(
        "--self-test", action="store_true",
        help="dependency-free wire-format and FFT normalization check",
    )
    parser.add_argument("--captures", type=int, default=12)
    parser.add_argument("--timeout", type=float, default=8.0)
    parser.add_argument("--fft-size", type=int, default=32768)
    parser.add_argument("--min-khz", type=float, default=700.0)
    parser.add_argument("--max-khz", type=float, default=850.0)
    parser.add_argument("--smooth-hz", type=float, default=150.0)
    parser.add_argument("--floor-db", type=float, default=-110.0)
    parser.add_argument("--ceiling-db", type=float, default=-10.0)
    parser.add_argument("--output", type=Path, default=Path("spectrum.png"))
    parser.add_argument("--title", default="STM32H743 direct-RF PA0 spectrum")
    parser.add_argument("--csv", type=Path)
    parser.add_argument("--save-npz", type=Path)
    return parser.parse_args()


def self_test() -> None:
    """Exercise wire layout, CRC, Hann FFT, dBFS, and frequency mapping."""
    sample_rate = 4_000_000
    count = 4096
    tone_hz = 783_000.0
    amplitude = 800.0
    raw = [
        max(0, min(4095, round(1948.0 + amplitude * math.sin(
            2.0 * math.pi * tone_hz * index / sample_rate))))
        for index in range(count)
    ]
    payload = struct.pack(f"<{count}H", *raw)
    checksum = zlib.crc32(payload) & 0xFFFFFFFF
    frame = HEADER.pack(
        MAGIC, HEADER.size, 1, 7, sample_rate, count, 12,
        min(raw), max(raw), round(sum(raw) / count), 0,
        491_520, checksum, 0, 0,
    ) + payload
    decoded = HEADER.unpack(frame[:HEADER.size])
    assert decoded[0] == MAGIC and decoded[1] == HEADER.size
    assert decoded[4] == sample_rate and decoded[5] == count
    assert zlib.crc32(frame[HEADER.size:]) & 0xFFFFFFFF == decoded[12]

    mean = sum(raw) / count
    transformed = [
        complex((raw[index] - mean) *
                (0.5 - 0.5 * math.cos(2.0 * math.pi * index / (count - 1))))
        for index in range(count)
    ]
    # In-place iterative radix-2 FFT, intentionally standard-library-only so
    # firmware CI can verify the host convention before plotting deps exist.
    target = 0
    for index in range(1, count):
        bit = count >> 1
        while target & bit:
            target ^= bit
            bit >>= 1
        target ^= bit
        if index < target:
            transformed[index], transformed[target] = (
                transformed[target], transformed[index]
            )
    length = 2
    while length <= count:
        root = cmath.exp(-2j * math.pi / length)
        for start in range(0, count, length):
            twiddle = 1.0 + 0.0j
            half = length // 2
            for offset in range(half):
                even = transformed[start + offset]
                odd = transformed[start + offset + half] * twiddle
                transformed[start + offset] = even + odd
                transformed[start + offset + half] = even - odd
                twiddle *= root
        length *= 2
    peak_bin = max(range(1, count // 2), key=lambda item: abs(transformed[item]))
    measured_hz = peak_bin * sample_rate / count
    window_sum = sum(
        0.5 - 0.5 * math.cos(2.0 * math.pi * index / (count - 1))
        for index in range(count)
    )
    peak_dbfs = 20.0 * math.log10(
        abs(transformed[peak_bin]) * 2.0 /
        (ADC_FULL_SCALE_AMPLITUDE * window_sum)
    )
    expected_dbfs = 20.0 * math.log10(amplitude / ADC_FULL_SCALE_AMPLITUDE)
    assert abs(measured_hz - tone_hz) <= sample_rate / count
    assert abs(peak_dbfs - expected_dbfs) < 0.75
    print(
        f"self-test passed: {HEADER.size}-byte header, CRC={checksum:08x}, "
        f"peak={measured_hz / 1000:.3f} kHz, level={peak_dbfs:.2f} dBFS"
    )


def acquire(args: argparse.Namespace) -> tuple[list[Metadata], np.ndarray]:
    try:
        import serial
    except ImportError as exc:
        raise SystemExit(
            "missing serial dependency; run: python3 -m pip install -r requirements.txt"
        ) from exc
    if args.captures <= 0:
        raise ValueError("--captures must be positive")
    records: list[Metadata] = []
    arrays: list[np.ndarray] = []
    with serial.Serial(args.port, 115200, timeout=0.20, write_timeout=2.0) as port:
        port.dtr = True
        time.sleep(0.25)
        port.reset_input_buffer()
        reader = FramedSerial(port, args.timeout)
        for index in range(args.captures):
            metadata, samples = reader.capture()
            records.append(metadata)
            arrays.append(samples)
            print(
                f"capture {index + 1}/{args.captures}: seq={metadata.sequence} "
                f"ADC={metadata.minimum_code}..{metadata.maximum_code} "
                f"mean={metadata.mean_code} rails={metadata.near_rail_samples}",
                file=sys.stderr,
            )
            if metadata.core_clock_hz and metadata.capture_cycles:
                measured = metadata.sample_count * metadata.core_clock_hz / metadata.capture_cycles
                print(f"  DMA-measured rate: {measured:,.0f} samples/s "
                      f"(configured {metadata.sample_rate_hz:,})", file=sys.stderr)
    captures = np.vstack(arrays)
    if args.save_npz:
        args.save_npz.parent.mkdir(parents=True, exist_ok=True)
        np.savez_compressed(
            args.save_npz,
            samples=captures,
            metadata_json=json.dumps([asdict(record) for record in records]),
        )
    return records, captures


def load_npz(path: Path) -> tuple[list[Metadata], np.ndarray]:
    with np.load(path, allow_pickle=False) as archive:
        captures = archive["samples"].copy()
        encoded = archive["metadata_json"]
        text = encoded.item() if encoded.ndim == 0 else str(encoded)
        records = [Metadata(**item) for item in json.loads(text)]
    return records, captures


def main() -> int:
    args = parse_arguments()
    if args.self_test:
        self_test()
        return 0
    if np is None or plt is None:
        print(
            "missing plotting dependency; run: "
            "python3 -m pip install -r requirements.txt",
            file=sys.stderr,
        )
        return 2
    try:
        if args.input_npz:
            metadata, captures = load_npz(args.input_npz)
        else:
            metadata, captures = acquire(args)
        render(
            metadata,
            captures,
            args.output,
            args.fft_size,
            args.min_khz,
            args.max_khz,
            args.smooth_hz,
            args.floor_db,
            args.ceiling_db,
            args.csv,
            args.title,
        )
    except (OSError, RuntimeError, TimeoutError, ValueError) as exc:
        print(f"capture failed: {exc}", file=sys.stderr)
        return 1
    print(f"wrote {args.output}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
