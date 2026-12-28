#!/usr/bin/env python3
"""Turn a probe_harts register/stack snapshot into an offline GDB backtrace.

Use the ELF from the flashed build, preferably compiled with -O3 -g.
--fault-context reconstructs the interrupted registers only for the audited
32-byte HardFault_Handler prologue; it refuses a different handler layout.
The resulting core contains captured stack bytes, not a complete RAM dump.
"""
import argparse
import json
from pathlib import Path
import struct
import subprocess

from elftools.elf.elffile import ELFFile


def make_core(record, elf_path, fault_context=False, unwind_libstdcxx=False):
    registers = [int(record["dpc"], 0)] + [
        int(record["gprs"][f"x{i}"], 0) for i in range(1, 32)]
    stack_base = int(record["sp"], 0)
    stack = struct.pack(f"<{len(record['stack'])}I", *record["stack"])
    if fault_context:
        with elf_path.open("rb") as stream:
            elf = ELFFile(stream)
            handler = elf.get_section_by_name(".symtab").get_symbol_by_name(
                "HardFault_Handler")[0]
            start, size = handler["st_value"], handler["st_size"]
            section = elf.get_section(handler["st_shndx"])
            offset = start - section["sh_addr"]
            prologue = section.data()[offset:offset + 14]
        expected = struct.pack("<7H", 0x1101, 0xce16, 0xcc2e, 0xca32,
                               0xc836, 0xc63a, 0xc43e)
        if (prologue != expected or not start <= registers[0] < start + size
                or int(record["mcause"], 0) & 0x80000000):
            raise ValueError("snapshot is not in the audited HardFault handler")
        if len(stack) < 32:
            raise ValueError("capture at least 8 stack words")
        for reg, offset in ((5, 28), (11, 24), (12, 20), (13, 16),
                            (14, 12), (15, 8)):
            registers[reg] = struct.unpack_from("<I", stack, offset)[0]
        registers[0] = int(record["mepc"], 0)
        registers[2] = stack_base + 32

    if unwind_libstdcxx:
        # This toolchain's prebuilt libstdc++ has source debug information
        # but no CFI for _M_replace. GDB otherwise uses its current RA and
        # invents a recursive frame. Restore its audited saved registers.
        with elf_path.open("rb") as stream:
            elf = ELFFile(stream)
            matches = [symbol for symbol in elf.get_section_by_name(
                ".symtab").iter_symbols() if "_M_replaceE" in symbol.name
                and symbol["st_value"] <= registers[0]
                < symbol["st_value"] + symbol["st_size"]]
            if not matches:
                raise ValueError("PC is not inside libstdc++ _M_replace")
            function = matches[0]
            section = elf.get_section(function["st_shndx"])
            offset = function["st_value"] - section["sh_addr"]
            prologue = section.data()[offset:offset + 40]
        if (prologue[:6] != struct.pack("<3H", 0x7179, 0xd04a, 0xcc52)
                or prologue[36:40] != struct.pack("<2H", 0xd606, 0xca56)):
            raise ValueError("libstdc++ _M_replace prologue differs from audited layout")
        base = registers[2] - stack_base
        if len(stack) < base + 48:
            raise ValueError("capture more stack words for the libstdc++ frame")
        for reg, offset in ((1, 44), (8, 40), (9, 36), (18, 32), (19, 28),
                            (20, 24), (21, 20), (22, 16), (23, 12)):
            registers[reg] = struct.unpack_from("<I", stack, base + offset)[0]
        registers[0] = registers[1]
        registers[2] += 48

    # Linux RV32 NT_PRSTATUS: user_regs_struct is PC followed by x1..x31.
    # elf_prstatus_common is 72 bytes on RV32; pr_fpvalid follows the GPRs.
    status = bytearray(204)
    struct.pack_into("<h", status, 12, 11)
    struct.pack_into("<I", status, 24, 1)
    struct.pack_into("<32I", status, 72, *registers)
    note = struct.pack("<III", 5, len(status), 1) + b"CORE\0\0\0\0" + status
    ident = b"\x7fELF\x01\x01\x01\x03" + bytes(8)
    header = struct.pack("<16sHHIIIIIHHHHHH", ident, 4, 243, 1, 0,
                         52, 0, 3, 52, 32, 2, 0, 0, 0)
    notes = struct.pack("<8I", 4, 0x100, 0, 0, len(note), 0, 0, 4)
    memory = struct.pack("<8I", 1, 0x1000, stack_base, 0,
                         len(stack), len(stack), 6, 4)
    return ((header + notes + memory).ljust(0x100, b"\0") + note).ljust(
        0x1000, b"\0") + stack


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--probe", type=Path, required=True)
    parser.add_argument("--elf", type=Path, required=True)
    parser.add_argument("--core", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--gdb", default="gdb-multiarch")
    parser.add_argument("--fault-context", action="store_true")
    parser.add_argument("--unwind-libstdcxx", action="store_true",
                        help="restore the audited 48-byte _M_replace frame lacking CFI")
    args = parser.parse_args()
    record = json.loads(args.probe.read_text())["hart1"]
    args.core.write_bytes(make_core(record, args.elf, args.fault_context,
                                   args.unwind_libstdcxx))
    result = subprocess.run([args.gdb, "--batch", "-q", "-iex",
        "set debuginfod enabled off", str(args.elf), "-c", str(args.core),
        "-ex", "set pagination off", "-ex", "bt 30", "-ex", "info registers"],
        stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    args.output.write_text(result.stdout)
    print(result.stdout, end="")
    result.check_returncode()


if __name__ == "__main__":
    main()
