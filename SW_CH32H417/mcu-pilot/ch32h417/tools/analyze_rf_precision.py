#!/usr/bin/env python3
"""Compare native RF DDC libraries on weak RF beside a stronger AM carrier."""
import argparse
import ctypes
from pathlib import Path
import numpy as np


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("libraries", nargs="+", type=Path)
    args = parser.parse_args()
    time = np.arange(2_000_000)/2_000_000
    for amplitude in [1, 2, 4, 10]:
        raw = np.round(2048 + amplitude*np.cos(2*np.pi*781234*time) +
                       20*np.cos(2*np.pi*792000*time)).astype(np.uint16)
        print("Wanted ADC amplitude:", amplitude)
        for path in args.libraries:
            library = ctypes.CDLL(str(path.resolve()))
            library.convert_frame.argtypes = [ctypes.c_void_p, ctypes.c_size_t, ctypes.c_void_p]
            library.convert_frame.restype = ctypes.c_size_t
            output = np.zeros((50000, 2), np.int16)
            count = library.convert_frame(raw.ctypes.data, len(raw), output.ctypes.data)
            if count < 257 or count > len(output):
                raise RuntimeError(f"invalid DDC output count {count}")
            iq = output[256:count, 0].astype(float) + 1j*output[256:count, 1]
            oscillator = np.exp(2j*np.pi*3234*np.arange(len(iq))/48000)
            gain = np.mean(iq/oscillator)
            noise = np.mean(abs(iq-gain*oscillator)**2)
            print(f"  {path}: amplitude={abs(gain):.3f}, SNR={10*np.log10(abs(gain)**2/noise):.3f} dB")


if __name__ == "__main__":
    main()
