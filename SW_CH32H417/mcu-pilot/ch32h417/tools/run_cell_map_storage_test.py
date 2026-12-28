#!/usr/bin/env python3
"""Compare shared DRM maps with independent dynamically allocated reference maps."""
import argparse
from pathlib import Path
import subprocess


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", type=Path, required=True)
    parser.add_argument("--sanitize", action="store_true")
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[3]
    source = root / "dream-2.3/src/ofdmcellmapping/CellMappingTable.cpp"
    build = args.build_dir.resolve()
    build.mkdir(parents=True, exist_ok=True)
    reference = build / "reference_cell_map.cpp"
    reference.write_text(source.read_text().replace(
        "#ifdef DREAM_CH32H417", "#if defined(DREAM_CH32H417) && !defined(DREAM_CELL_MAP_REFERENCE)"))
    flags = ["c++", "-std=gnu++11", "-O2", "-g", "-DDREAM_PORTABLE=1",
             "-DDREAM_REAL_FLOAT=1", "-DDREAM_CH32H417=1",
             "-DDREAM_CH32_COMPACT_EQUSIG=1", "-DHAVE_STDINT_H=1",
             "-I" + str(root / "dream-2.3/src"), "-I" + str(source.parent),
             "-I" + str(root / "mcu-pilot/ch32h417/include")]
    if args.sanitize:
        flags += ["-fsanitize=address,undefined", "-fno-omit-frame-pointer"]
    objects = []
    for name, path, extra in [
        ("compact", source, []),
        ("reference", reference, ["-DDREAM_CELL_MAP_REFERENCE=1", "-DCCellMappingTable=CReferenceCellMappingTable"]),
        ("tables", root / "dream-2.3/src/tables/TableCarMap.cpp", []),
        ("test", root / "mcu-pilot/ch32h417/tests/cell_map_storage_test.cpp", []),
    ]:
        obj = build / f"{name}.o"
        subprocess.run(flags + extra + ["-c", str(path), "-o", str(obj)], check=True)
        objects.append(str(obj))
    binary = build / "cell-map-storage-test"
    subprocess.run(flags + objects + ["-o", str(binary)], check=True)
    subprocess.run([str(binary)], check=True)


if __name__ == "__main__":
    main()
