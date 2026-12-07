#!/usr/bin/env python3
from __future__ import annotations

import argparse
import json
import os
import struct
from pathlib import Path

TOC_ROW = struct.Struct("<IIIH")
SECTOR = 0x800
COPY_ENTRY = 0


def layouts(gen: Path) -> dict[tuple[int, int], tuple[int, int]]:
    found = {}
    entries = [e for e in json.loads((gen / "resident.json").read_text()).values()]
    entries += [json.loads(p.read_text()) for p in sorted((gen / "ov").glob("*.json"))]
    for entry in entries:
        destination, first_word, code_begin, code_end = entry["layout"]
        if code_end > code_begin:
            found[(destination, first_word)] = (code_begin, code_end)
    return found


def strip_archive(data: bytearray, code: dict) -> int:
    zeroed = 0
    (count,) = struct.unpack_from("<I", data, 0)
    offset = SECTOR
    for row in range(1, count + 1):
        size, destination, first_word, kind = TOC_ROW.unpack_from(data, 16 * row)
        if kind == COPY_ENTRY and (destination, first_word) in code:
            begin, end = code[(destination, first_word)]
            start = offset + begin - destination
            data[start : start + end - begin] = bytes(end - begin)
            zeroed += end - begin
        offset += (size + SECTOR - 1) & ~(SECTOR - 1)
    return zeroed


def main() -> None:
    ap = argparse.ArgumentParser(
        description="Copy an extracted disc folder with every program image's code bytes zeroed."
    )
    ap.add_argument("--gen", type=Path, required=True, help="the build's gen folder")
    ap.add_argument("--tree", type=Path, required=True)
    ap.add_argument("--out", type=Path, required=True)
    args = ap.parse_args()

    code = layouts(args.gen)
    archives = zeroed = 0
    for root, _dirs, files in os.walk(args.tree):
        for name in files:
            source = Path(root) / name
            target = args.out / source.relative_to(args.tree)
            target.parent.mkdir(parents=True, exist_ok=True)
            target.unlink(missing_ok=True)
            if source.suffix.upper() != ".EMI":
                target.symlink_to(source.resolve())
                continue
            data = bytearray(source.read_bytes())
            stripped = strip_archive(data, code)
            target.write_bytes(data)
            archives += stripped > 0
            zeroed += stripped
    print(f"strip_code: {zeroed} code bytes zeroed in {archives} archives")


if __name__ == "__main__":
    main()
