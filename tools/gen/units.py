#!/usr/bin/env python3

from __future__ import annotations

import argparse
import json
import shlex
import sys
from pathlib import Path


def image_of(asm_dir: str) -> str:
    parts = asm_dir.strip('"').split("/")
    if parts[0] == "build":
        parts = parts[1:]
    parts = parts[1:]
    if parts and parts[-1] == "hand":
        parts = parts[:-1]
    return "/".join(parts)


def load_units(decomp: Path) -> list[dict]:
    db = decomp / "build" / "meson" / "compile_commands.json"
    if not db.exists():
        sys.exit(f"{db} is missing: run `meson setup build/meson` in the decomp first")
    units = []
    for entry in json.loads(db.read_text()):
        if not (entry["file"].endswith(".c") and entry["output"].startswith("src+")):
            continue
        args = shlex.split(entry["command"])
        image = None
        includes = []
        for arg in args:
            if arg.startswith("-DASM_DIR="):
                image = image_of(arg.split("=", 1)[1])
            elif arg.startswith("-I") and not arg.startswith("-I/"):
                inc = arg[2:]
                if inc not in (".", "include/psyq"):
                    includes.append((decomp / inc).resolve().as_posix())
        src = (Path(entry["directory"]) / entry["file"]).resolve()
        if not src.exists():
            continue
        units.append(
            {
                "image": image,
                "file": src.as_posix(),
                "includes": includes,
                "object": (db.parent / entry["output"]).as_posix(),
            }
        )
    units.sort(key=lambda u: (u["image"] or "", u["file"]))
    return units


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("--decomp", type=Path, required=True)
    ap.add_argument("--image", action="append", help="keep only these image ids")
    args = ap.parse_args()
    units = load_units(args.decomp.resolve())
    if args.image:
        units = [u for u in units if u["image"] in args.image]
    json.dump(units, sys.stdout, indent=1)
    sys.stdout.write("\n")


if __name__ == "__main__":
    main()
