#!/usr/bin/env python3
"""Count executed V3F frontend instructions and data accesses using Unicorn.

This executes the built RV32 ELF, not a host recompile. Counts are exact for
the supplied inputs; they are NOT hardware cycles or a model of SRAM stalls.
Requires unicorn, capstone, pyelftools and the matching RISC-V addr2line tool. Build the
V3F ELF with V3_DDC_EXTRA_CFLAGS=-g for inline/source attribution.
"""
import argparse
from collections import Counter, defaultdict
import hashlib
import json
from pathlib import Path
import struct
import subprocess

from elftools.elf.elffile import ELFFile
from unicorn import Uc, UC_ARCH_RISCV, UC_MODE_RISCV32, UC_HOOK_CODE, UC_HOOK_MEM_READ, UC_HOOK_MEM_WRITE, UC_MEM_WRITE
from unicorn import riscv_const as rv
from capstone import Cs, CS_ARCH_RISCV, CS_MODE_RISCV32, CS_MODE_RISCVC


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--elf", type=Path, required=True)
    parser.add_argument("--addr2line", default="riscv-none-elf-addr2line")
    parser.add_argument("--blocks", type=int, default=40)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    if not 1 <= args.blocks <= 1000:
        parser.error("blocks must be 1..1000")
    machine = Uc(UC_ARCH_RISCV, UC_MODE_RISCV32)
    machine.mem_map(0, 0x10000)
    machine.mem_map(0x20000000, 0x200000)
    stop = 0x10000000
    machine.mem_map(stop, 0x1000)
    symbols = {}
    with args.elf.open("rb") as stream:
        elf = ELFFile(stream)
        if elf.elfclass != 32 or elf.header.e_machine != "EM_RISCV":
            parser.error("expected a 32-bit RISC-V ELF")
        for segment in elf.iter_segments():
            if segment.header.p_type == "PT_LOAD" and segment.header.p_filesz:
                machine.mem_write(segment.header.p_vaddr, segment.data())
        for symbol in elf.get_section_by_name(".symtab").iter_symbols():
            if symbol.name:
                symbols[symbol.name] = (symbol.entry.st_value, symbol.entry.st_size)
    for required in ("ddc", "adc_bank", "dream_ch32_rf_ddc_init", "dream_ch32_rf_ddc_process_frontend"):
        if required not in symbols:
            parser.error(f"ELF is missing {required}")
    state = symbols["ddc"][0]
    adc = symbols["adc_bank"][0]
    output = 0x20190000
    machine.reg_write(rv.UC_RISCV_REG_SP, 0x20107e00)
    machine.reg_write(rv.UC_RISCV_REG_GP, symbols.get("__global_pointer$", (0, 0))[0])

    def call(name, *arguments):
        for index, argument in enumerate(arguments):
            machine.reg_write(getattr(rv, f"UC_RISCV_REG_A{index}"), argument)
        machine.reg_write(rv.UC_RISCV_REG_RA, stop)
        machine.emu_start(symbols[name][0], stop, count=2000000)
        if machine.reg_read(rv.UC_RISCV_REG_PC) != stop:
            raise RuntimeError(f"{name} exceeded the instruction limit")
        return machine.reg_read(rv.UC_RISCV_REG_A0)

    if call("dream_ch32_rf_ddc_init", state, 778000, 0):
        raise RuntimeError("DDC initialization failed")
    pcs = Counter()
    accesses = defaultdict(Counter)
    ranges = [(start, start + size, name) for name, (start, size) in symbols.items()
              if size and ("Fast" in name or name == "ddc")]
    ranges += [(adc, adc + 3200, "ADC DMA banks"),
               (0x20107600, 0x20107e00, "V3F stack"),
               (output, output + 80, "IQ output")]

    def instruction(uc, address, size, _):
        pcs[address] += 1

    def memory(uc, kind, address, size, value, _):
        category = next((name for start, end, name in ranges if start <= address < end),
                        "flash/other" if address < 0x20000000 else "SRAM/other")
        operation = "writes" if kind == UC_MEM_WRITE else "reads"
        accesses[category][operation] += 1
        accesses[category][operation + "_bytes"] += size

    machine.hook_add(UC_HOOK_CODE, instruction)
    machine.hook_add(UC_HOOK_MEM_READ | UC_HOOK_MEM_WRITE, memory)
    random = 0x12345678
    digest = hashlib.sha256()
    per_block = []
    for block in range(args.blocks):
        samples = []
        for _ in range(800):
            random = (random * 1664525 + 1013904223) & 0xffffffff
            samples.append((random >> 20) & 4095)
        bank = adc + (block & 1) * 1600
        machine.mem_write(bank, struct.pack("<800H", *samples))
        before = pcs.total()
        pairs = call("dream_ch32_rf_ddc_process_frontend", state, bank, 800, output, 20)
        if not 0 < pairs <= 20:
            raise RuntimeError(f"invalid output pair count {pairs}")
        digest.update(machine.mem_read(output, pairs * 4))
        per_block.append({"block": block, "pairs": pairs, "instructions": pcs.total() - before})

    addresses = sorted(pcs)
    locations = subprocess.check_output([args.addr2line, "-C", "-f", "-e", str(args.elf)] +
        [hex(address) for address in addresses], text=True).splitlines()
    disassembler = Cs(CS_ARCH_RISCV, CS_MODE_RISCV32 | CS_MODE_RISCVC)
    functions = Counter()
    operations = Counter()
    hot = []
    for index, address in enumerate(addresses):
        function, location = locations[2 * index:2 * index + 2]
        count = pcs[address]
        functions[function] += count
        decoded = next(disassembler.disasm(bytes(machine.mem_read(address, 4)), address, count=1))
        operations[decoded.mnemonic] += count
        hot.append({"address": hex(address), "count": count,
                    "instruction": f"{decoded.mnemonic} {decoded.op_str}",
                    "function": function, "source": location})
    result = {"elf": str(args.elf.resolve()), "elf_sha256": hashlib.sha256(args.elf.read_bytes()).hexdigest(),
              "blocks": args.blocks, "adc_samples": args.blocks * 800,
              "output_sha256": digest.hexdigest(),
              "state_sha256": hashlib.sha256(machine.mem_read(state, symbols["ddc"][1])).hexdigest(),
              "instructions": pcs.total(),
              "instructions_per_block": pcs.total() / args.blocks,
              "per_block": per_block, "functions": dict(functions.most_common()),
              "operations": dict(operations.most_common()), "data_accesses": accesses,
              "hot_instructions": sorted(hot, key=lambda item: item["count"], reverse=True)}
    args.output.write_text(json.dumps(result, indent=2) + "\n")
    print(json.dumps({key: result[key] for key in ("blocks", "instructions_per_block", "output_sha256", "functions", "data_accesses")}, indent=2))


if __name__ == "__main__":
    main()
