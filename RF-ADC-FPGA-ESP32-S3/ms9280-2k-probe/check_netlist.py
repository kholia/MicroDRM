import json
import subprocess
import sys
from collections import Counter
from graphlib import TopologicalSorter
from pathlib import Path

import numpy as np

spi = '--spi' in sys.argv
if not spi:
    time = np.arange(640 * 73) / 30_720_000
    upper = 180 * np.cos(2 * np.pi * 7_683_000 * time)
    lower = 80 * np.cos(2 * np.pi * 7_674_000 * time)
    samples = np.rint(512 + upper + lower).astype(int)
    assert samples.min() >= 0 and samples.max() < 1024
    Path('samples.hex').write_text(''.join(f'{sample:03x}\n' for sample in samples))

netlist = 'spi-synth.json' if spi else 'synth.json'
top = 'ms9280_2k_spi' if spi else 'ms9280_2k_probe'
module = json.loads(Path(netlist).read_text())['modules'][top]
cells = list(module['cells'].values())
ports = {name: port['bits'] for name, port in module['ports'].items()}
register_types = {'$_SDFF_PP0_', '$_SDFF_PP1_', '$_SDFFE_PP0P_'}
registers = [c for c in cells if c['type'] in register_types]
luts = {c['connections']['Y'][0]: c for c in cells if c['type'] == '$lut'}
assert len(cells) == len(registers) + len(luts) + sum(c['type'] == '$scopeinfo' for c in cells)
graph = TopologicalSorter({out: [b for b in c['connections']['A'] if b in luts]
                           for out, c in luts.items()})

def bit(n):
    if n in ('0','1'):
        return n
    assert isinstance(n, int), n
    return f'b[{n}]'

def value(bits):
    return ' | '.join(f'({bit(b)} << {i})' for i,b in enumerate(bits)) or '0'

body = []
for n in graph.static_order():
    cell = luts[n]
    word = int(cell['parameters']['LUT'], 2)
    body.append(f'{bit(n)} = (0x{word:x}u >> ({value(cell["connections"]["A"])})) & 1u;')

register_next = []
register_update = []
for i,c in enumerate(registers):
    wires = {port: bit(bs[0]) for port,bs in c['connections'].items()}
    reset = int(c['type'] == '$_SDFF_PP1_')
    data = wires['D']
    if 'E' in wires:
        data = f'{wires["E"]} ? {data} : ({wires["Q"]})'
    register_next.append(f'next[{i}] = {wires["R"]} ? {reset} : ({data});')
    register_update.append(f'{wires["Q"]} = next[{i}];')

set_adc = '\n'.join(f'{bit(b)} = (word >> {i}) & 1u;' for i,b in enumerate(ports['adc_data']))
if spi:
    ncs, sck, mosi = (bit(ports[p][0]) for p in ('spi_ncs', 'spi_sck', 'spi_data'))
    output_cpp = f"""if (old_ncs && !{ncs}) {{
            start = n;
            packet = 0;
            bits = 0;
        }}
        if (!{ncs} && !old_sck && {sck}) {{
            packet = (packet << 1) | {mosi};
            ++bits;
        }}
        if (!old_ncs && {ncs}) {{
            if (bits != 40) return 2;
            int16_t i = packet >> 16;
            int16_t q = packet;
            std::cout << start << ' ' << i << ' ' << q << ' '
                << ((packet >> 39) & 1) << ' ' << ((packet >> 32) & 127) << '\n';
        }}
        old_ncs = {ncs};
        old_sck = {sck};"""
else:
    output_cpp = f"""if ({bit(ports['out_valid'][0])}) {{
            int16_t i = {value(ports['i_out'])};
            int16_t q = {value(ports['q_out'])};
            std::cout << n << ' ' << i << ' ' << q << ' ' << int({bit(ports['out_otr'][0])}) << '\n';
        }}"""
output_cpp = output_cpp.replace("'\n'", "'\\n'")
cpp = f"""
#include <cstdint>
#include <fstream>
#include <iostream>
#include <string>
uint8_t b[10000], next[{len(registers)}];
void evaluate() {{
    {chr(10).join(body)}
}}
void tick(unsigned word, bool reset, bool otr) {{
    {set_adc}
    {bit(ports['rst'][0])} = reset;
    {bit(ports['adc_otr'][0])} = otr;
    evaluate();
    {chr(10).join(register_next)}
    {chr(10).join(register_update)}
    evaluate();
}}
int main() {{
    for(int i = 0; i < 3; ++i) tick(512, true, false);
    std::ifstream adc("samples.hex");
    std::string line;
    int n = 0;
    bool old_ncs = true, old_sck = false;
    unsigned bits = 0;
    uint64_t packet = 0;
    int start = 0;
    while (adc >> line) {{
        tick(std::stoul(line, nullptr, 16), false, n == 642);
        {output_cpp}
        ++n;
    }}
}}
"""
Path('probe_sim.cpp').write_text(cpp)
subprocess.run(['g++','-O1','-std=c++17','-o','probe_sim','probe_sim.cpp'],check=True)
out = subprocess.check_output(['./probe_sim'], text=True)
output_path = Path('spi_samples.txt' if spi else 'probe_samples.txt')
output_path.write_text(out)
rows = np.loadtxt(output_path, dtype=int)
assert len(rows) >= 65
assert np.all(np.diff(rows[:,0]) == 640)
assert np.count_nonzero(rows[:,3]) == 1
signal = rows[-64:,1]+1j*rows[-64:,2]
spectrum = abs(np.fft.fft(signal))
indices = np.argsort(spectrum)[-2:]
peaks_hz = np.fft.fftfreq(len(signal), d=1/48000)[indices]
assert set(np.rint(peaks_hz).astype(int)) == {3000,-6000}, peaks_hz
peak_ratio = spectrum[4]/spectrum[-8]
assert 2 < peak_ratio < 3, peak_ratio
print(Counter(c['type'] for c in cells))
print(f"{len(rows)} output samples, each 640 input clocks apart")
print(f"Preserved both sidebands at {peaks_hz} Hz, magnitude ratio {peak_ratio:.4f}")
print("Injected ADC overrange event reported once")
if spi:
    reference = np.loadtxt('probe_samples.txt', dtype=int)
    assert np.array_equal(rows[:,1:4], reference[:,1:4])
    assert np.array_equal(rows[:,4], np.arange(len(rows)) % 128)
    print('SPI framing preserved every I/Q word, the sequence, and the overrange flag')
