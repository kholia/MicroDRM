#!/usr/bin/env python3
"""Compare CH32 stereo S16 IQ captures and optionally probe DRM mode-B pilots."""
import argparse
from pathlib import Path
import wave

import numpy as np


def load_iq(path):
    with wave.open(str(path)) as source:
        if source.getnchannels() != 2 or source.getsampwidth() != 2:
            raise ValueError(f"{path}: expected stereo signed 16-bit IQ")
        rate = source.getframerate()
        samples = np.frombuffer(source.readframes(source.getnframes()), "<i2").reshape(-1, 2)
    if not len(samples):
        raise ValueError(f"{path}: empty capture")
    return rate, samples


def pilot_probe(iq, rate):
    """Approximate the 4096-point/9-spectrum live acquisition decisions.

    This examines complex IQ directly. The receiver also applies its real-input
    Hilbert projection, so this is a diagnostic, not an independent CRC oracle.
    """
    if rate != 48000 or len(iq) < 4096 + 9 * 1280:
        return "insufficient 48 ksps data"
    spectra = [abs(np.fft.fft(iq[start:start+4096] * np.hamming(4096)))[:2049]**2
               for start in range(0, len(iq)-4096, 1280)]
    best, best_hz, matches = 0.0, None, 0
    for block in range(0, len(spectra)-8, 9):
        power = np.mean(spectra[block:block+9], axis=0)
        left, right = power.copy(), power.copy()
        for i in range(1, len(power)):
            left[i] = .87 * left[i-1] + .13 * power[i]
        for i in range(len(power)-2, -1, -1):
            right[i] = .87 * right[i+1] + .13 * power[i]
        equalized = power / np.maximum((left+right)/2, 1e-30)
        correlation = equalized[64:1857] + equalized[192:1985] + equalized[256:2049]
        peaks = np.sort(np.vstack((equalized[64:1857], equalized[192:1985],
                                   equalized[256:2049])), axis=0)
        valid = ((peaks[1] >= .99 * peaks[2]) | (peaks[0] >= .8 * peaks[2]))
        scores = np.where(valid, correlation, 0)
        index = int(np.argmax(scores))
        if scores[index] > best:
            best, best_hz = float(scores[index]), index * rate / 4096
        matches += int(scores[index] > 9)
    return f"best score={best:.3f}, DC={best_hz} Hz, accepted batches={matches}"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("captures", nargs="+", type=Path)
    parser.add_argument("--fft-size", type=int, default=8192)
    parser.add_argument("--output", type=Path)
    parser.add_argument("--pilots", action="store_true")
    args = parser.parse_args()
    if args.fft_size < 2 or args.fft_size & (args.fft_size-1):
        parser.error("FFT size must be a power of two")
    if args.output:
        import matplotlib
        matplotlib.use("Agg")
        import matplotlib.pyplot as plt
        plt.figure(figsize=(12, 5))
    for path in args.captures:
        rate, samples = load_iq(path)
        iq = samples[:, 0].astype(float) + 1j * samples[:, 1]
        count = len(iq) // args.fft_size
        if count == 0:
            raise ValueError(f"{path}: shorter than FFT size")
        rows = iq[:count*args.fft_size].reshape(-1, args.fft_size)
        window = np.hanning(args.fft_size)
        power = np.mean(abs(np.fft.fft(rows*window, axis=1))**2, axis=0)
        power /= (32768 * window.sum())**2
        frequencies = np.fft.fftfreq(args.fft_size, 1/rate)
        print(f"{path}: {len(iq)/rate:.3f}s, I/Q ranges={samples.min(axis=0)}/{samples.max(axis=0)}, "
              f"RMS={np.sqrt(np.mean(abs(iq)**2)):.3f}")
        for low, high in [(-9000, -1000), (1000, 9000), (12000, 16000)]:
            band = power[(frequencies >= low) & (frequencies < high)]
            print(f"  {low}..{high} Hz: {10*np.log10(max(float(np.mean(band)), 1e-30)):.2f} dBFS/bin")
        if args.pilots:
            print("  mode-B pilots:", pilot_probe(iq, rate))
            print("  conjugated:", pilot_probe(np.conj(iq), rate))
        if args.output:
            plt.plot(np.fft.fftshift(frequencies)/1000,
                     10*np.log10(np.maximum(np.fft.fftshift(power), 1e-30)), label=path.stem)
    if args.output:
        plt.title("CH32H417 filtered IQ")
        plt.xlabel("Frequency relative to RF tune (kHz)")
        plt.ylabel("Average complex FFT power (dBFS/bin)")
        plt.grid()
        plt.legend()
        plt.tight_layout()
        plt.savefig(args.output)


if __name__ == "__main__":
    main()
