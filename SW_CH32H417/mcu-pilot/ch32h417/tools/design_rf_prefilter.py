#!/usr/bin/env python3
"""Reproduce the 17-tap all-alias RF filter and compare the previous filter."""
import argparse
import numpy as np


def response(coefficients, frequencies):
    return np.exp(-2j*np.pi*np.asarray(frequencies)[...,None] *
                  np.arange(len(coefficients))/2_000_000) @ coefficients


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", help="optional response plot")
    args = parser.parse_args()
    center = 782500
    image_frequencies = sorted({abs(((center+k*250000+1e6) % 2e6)-1e6)
                                for k in range(8)} - {center})
    taps = np.array([1.])
    for frequency in image_frequencies + [521000]:
        taps = np.convolve(taps, [1, -2*np.cos(2*np.pi*frequency/2e6), 1])
    taps /= abs(response(taps, center))
    taps = np.round(taps*32768)/32768
    legacy_half = [5131,7192,11291,13191,-21,-873,-9978,-17080,-7544]
    legacy = np.array(legacy_half+legacy_half[-2::-1])/32768
    print("Alias centers:", image_frequencies)
    print("Q15 half coefficients:", np.round(taps[:9]*32768).astype(int).tolist())
    print("Q15 L1 norm:", round(np.sum(abs(taps))*32768))
    for name, coefficients in [("legacy", legacy), ("all-alias", taps)]:
        magnitude = abs(response(coefficients, center+250000*np.arange(8)))
        penalty = 10*np.log10(np.sum(magnitude**2)/magnitude[0]**2)
        print(f"{name}: white-noise folding penalty at channel center={penalty:.6f} dB")
    if args.output:
        import matplotlib
        matplotlib.use("Agg")
        import matplotlib.pyplot as plt
        frequencies = np.linspace(0, 1e6, 16385)
        for name, coefficients in [("legacy", legacy), ("all-alias", taps)]:
            plt.plot(frequencies/1000, 20*np.log10(np.maximum(abs(response(coefficients, frequencies)), 1e-8)), label=name)
        plt.ylim(-100, 12)
        plt.xlabel("RF frequency (kHz)")
        plt.ylabel("Response (dB)")
        plt.title("17-tap RF filters before 8:1 sampling")
        plt.grid()
        plt.legend()
        plt.tight_layout()
        plt.savefig(args.output)


if __name__ == "__main__":
    main()
