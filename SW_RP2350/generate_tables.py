"""Generate Q15 oscillator and Q14 FIR tables for the MW receiver."""
import math
import sys

def values(name, data):
    print('#[cfg_attr(target_arch = "arm", unsafe(link_section = ".data.mw_ddc_tables"))]')
    print(f"pub static {name}: [i16; {len(data)}] = [")
    for start in range(0, len(data), 12):
        print("    " + ", ".join(map(str, data[start:start + 12])) + ",")
    print("];")

def fir(sample_rate, output_rate, cic_ratio):
    # Windowed inverse of the CIC droop, including a transition band before
    # folding. The response above the compensator's cutoff is zero.
    taps = 127
    half = taps // 2
    cutoff = 15_000 if output_rate == 48_000 else 11_000
    points = 512
    result = []
    for n in range(-half, half + 1):
        response = 0
        for p in range(points):
            f = (p + 0.5) * cutoff / points
            x = math.pi * f / sample_rate
            gain = (math.sin(x) / (cic_ratio * math.sin(x / cic_ratio))) ** 3
            response += math.cos(2 * x * n) / gain
        a = math.pi * n / half
        result.append(response * (0.42 + 0.5 * math.cos(a) + 0.08 * math.cos(2 * a)))
    scale = 16384 / sum(result)
    quantized = [round(value * scale) for value in result]
    quantized[half] += 16384 - sum(quantized)
    return quantized

if __name__ == "__main__":
    values("SINE", [round(32767 * math.sin(2 * math.pi * n / 1024)) for n in range(1024)])
    profiles = [(2880, 20, 20), (2400, 10, 10),
                (480, 5, 5), (384, 4, 4), (288, 4, 3)]
    for rate, narrow_ratio, wide_ratio in profiles:
        for output, ratio in [(24000, narrow_ratio), (48000, wide_ratio)]:
            values(f"FIR_{rate}_{output}", fir(rate * 1000 // ratio, output, ratio))
