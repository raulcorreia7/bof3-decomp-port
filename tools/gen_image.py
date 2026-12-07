#!/usr/bin/env python3
"""Generate the build inputs for program images linked into one native binary.

For the resident images named with --image it writes:

- (`units`, at configure) the game C units from the decomp's compile database, grouped by
  compile line for Meson, with each unit's shim headers;
- a linker script that pins every global the images own to its PS1 address
  (`NAME = 0x...;`, which overrides the native definition, so game data lives in the
  retail bytes the platform loads), and `PROVIDE`s every game function at its PS1
  address, so a function with no native body (a dropped unit) still links and a call to
  it reaches the dispatcher;
- the resident functions' dispatch entries (`tools/gen_dispatch.py` merges them).

SDK names (PsyQ headers, SDK units, symbol rows sourced to a PsyQ library) are left
out: PsyZ and the shim define them natively.

    tools/gen_image.py units --decomp ../bof3/decomp --image exe/slus_004_22 --gen build/gen ...
    tools/gen_image.py tables --decomp ../bof3/decomp --image exe/slus_004_22 --ld-out build/gen/resident.ld ...
"""

from __future__ import annotations

import argparse
import json
import re
import sys
import tomllib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import resident_statics  # noqa: E402
from elf32 import SHN_ABS, STT_FUNC, STT_OBJECT, Elf32  # noqa: E402
from unit_fixes import Fix  # noqa: E402
from unit_fixes import read as read_unit_fixes
from unit_keys import key_units  # noqa: E402
from units import load_units  # noqa: E402

ROOT = Path(__file__).resolve().parent.parent
STB_LOCAL = 0
IDENT = re.compile(r"^[A-Za-z_][A-Za-z0-9_]*$")
SPLAT_BOOKKEEPING = re.compile(
    r"_(VRAM|VRAM_END|ROM_START|ROM_END|TEXT_START|TEXT_END|DATA_START|DATA_END|"
    r"RODATA_START|RODATA_END|BSS_START|BSS_END|DATA_SIZE|BSS_SIZE|TEXT_SIZE|RODATA_SIZE)$"
)
SDK_SOURCE = re.compile(r"\bLIB(API|C|C2|CARD|CD|ETC|GPU|GTE|GS|MATH|PRESS|SND|SPU)\b")
ADDRESS_NAME = re.compile(r"\b(?:D|func)_([0-9A-F]{8})\b")


def sdk_names(decomp: Path) -> set[str]:
    names = set()
    proto = re.compile(r"\b([A-Za-z_]\w*)\s*\(")
    for h in (decomp / "include" / "psyq").rglob("*.h"):
        names |= set(proto.findall(h.read_text(errors="replace")))
    for line in (decomp / "config" / "sdk" / "library-units.jsonl").read_text().splitlines():
        row = json.loads(line)
        if row.get("symbol"):
            names.add(row["symbol"])
    for toml in (decomp / "config" / "symbols").glob("*.toml"):
        for table in tomllib.loads(toml.read_text()).values():
            for name, row in table.items():
                if isinstance(row, dict) and SDK_SOURCE.search(str(row.get("source", ""))):
                    names.add(name)
    return names


def symbol_rows(
    decomp: Path, images: list[str], sdk: set[str]
) -> tuple[dict[str, int], dict[str, int]]:
    """(data names -> address, function names -> address) for the images."""
    data: dict[str, int] = {}
    funcs: dict[str, int] = {}
    for image in images:
        elf = Elf32(decomp / "build" / "meson" / (image.replace("/", "+") + ".elf"))
        for s in elf.symbols:
            if s.bind != 1 or not IDENT.match(s.name) or s.name in sdk:
                continue
            if (
                s.name.startswith("_binary_")
                or s.name == "__main"
                or SPLAT_BOOKKEEPING.search(s.name)
            ):
                continue
            if s.shndx == 0:
                continue
            is_code = s.type == STT_FUNC or (
                s.shndx != SHN_ABS
                and s.shndx < len(elf.sections)
                and elf.sections[s.shndx].exec
                and s.type != STT_OBJECT
            )
            table = funcs if is_code else data
            prev = table.get(s.name)
            if prev is not None and prev != s.value:
                print(
                    f"warning: {s.name} has two addresses: 0x{prev:08X} and 0x{s.value:08X}; keeping the first",
                    file=sys.stderr,
                )
                continue
            table[s.name] = s.value
    for name in set(data) & set(funcs):
        del data[name]  # a code address seen as data in another image's view
    return data, funcs


def overlay_prefix(image: str) -> str:
    return "ov_" + image.removeprefix("emi/").replace("/", "_") + "__"


NO_DSE_FLAGS = ["-fno-tree-dse", "-fno-dse"]


def write_if_changed(path: Path, text: str) -> None:
    if not path.exists() or path.read_text() != text:
        path.write_text(text)


def address_names(decomp: Path) -> dict[str, int]:
    """Every `D_<ADDR>`/`func_<ADDR>` the sources spell: the name is its address."""
    found: dict[str, int] = {}
    for root in (decomp / "src", decomp / "include"):
        for p in root.rglob("*"):
            if p.suffix in (".c", ".h"):
                for m in ADDRESS_NAME.finditer(p.read_text(errors="replace")):
                    found[m[0]] = int(m[1], 16)
    return found


def write_ld(
    path: Path,
    data: dict[str, int],
    funcs: dict[str, int],
    spelled: dict[str, int],
    sym_prefix: str = "",
) -> None:
    lines = [
        "/* Generated by tools/gen_image.py; never edit. Game globals at their PS1 addresses. */"
    ]
    for name, addr in sorted(data.items(), key=lambda kv: (kv[1], kv[0])):
        lines.append(f"{sym_prefix}{name} = 0x{addr:08X};")
        if sym_prefix:
            # Explicit GCC asm("name") views emit unprefixed symbols even on PE/COFF.
            lines.append(f"PROVIDE({name} = 0x{addr:08X});")
    lines.append(
        "/* Game functions: native when built, else the PS1 address the dispatcher serves. */"
    )
    for name, addr in sorted(funcs.items(), key=lambda kv: (kv[1], kv[0])):
        lines.append(f"PROVIDE({sym_prefix}{name} = 0x{addr:08X});")
    lines.append(
        "/* Address names the sources spell that no image table holds (HAND_ASM models, views). */"
    )
    for name, addr in sorted(spelled.items(), key=lambda kv: (kv[1], kv[0])):
        if name not in data and name not in funcs:
            lines.append(f"PROVIDE({sym_prefix}{name} = 0x{addr:08X});")
    write_if_changed(path, "\n".join(lines) + "\n")


def is_sdk_unit(unit: dict, sdk: set[str]) -> bool:
    """A unit whose global definitions are all SDK functions: a PsyQ library member the decomp
    holds as C. PsyZ serves it, so the libsnd and libspu state it touches has one owner."""
    obj = Path(unit["object"])
    if not obj.is_file():
        return False
    defined = [s for s in Elf32(obj).symbols if s.bind != STB_LOCAL and s.shndx not in (0, SHN_ABS)]
    return bool(defined) and all(s.type == STT_FUNC and s.name in sdk for s in defined)


def sdk_ranges(decomp: Path, images: list[str]) -> list[tuple[int, int]]:
    """The [start, end) ranges of the images that are SDK library code (PsyZ serves the SDK)."""
    out = []
    for line in (decomp / "config" / "sdk" / "library-units.jsonl").read_text().splitlines():
        row = json.loads(line)
        image, _, addr = row["id"].partition("@")
        if image in images:
            out.append((int(addr, 16), int(addr, 16) + row.get("size", 0)))
    return out


def is_break_label(code: bytes) -> bool:
    """A label on a MIPS `break` (a divide trap inside a function), not a call target."""
    return len(code) >= 4 and (int.from_bytes(code[:4], "little") & 0xFC00003F) == 0x0000000D


def write_entries(
    path: Path,
    decomp: Path,
    images: list[str],
    funcs: dict[str, int],
    sdk: list[tuple[int, int]],
    statics: dict[str, list[resident_statics.Static]],
) -> None:
    """The resident images' functions and load layout:
    {image: {"functions": [[address, size, name], ...], "layout": [destination, first word,
    code begin, code end]}}. The executable is not an EMI entry: its layout is zeros.

    Only typed functions are call targets: an untyped label in a code section is a data table
    or splat bookkeeping, PROVIDEd for the link but never called. Pieces of SDK library
    members are left out like the SDK's named functions.
    """
    out: dict[str, dict] = {}
    for image in images:
        elf = Elf32(decomp / "build" / "meson" / (image.replace("/", "+") + ".elf"))
        rows = []
        for s in elf.functions():
            if funcs.get(s.name) != s.value or any(lo <= s.value < hi for lo, hi in sdk):
                continue
            sec = elf.sections[s.shndx]
            blob = elf.section_bytes(sec)[s.value - sec.addr : s.value - sec.addr + s.size]
            if is_break_label(blob):
                continue
            rows.append([s.value, s.size, s.name])
        rows += [[st.address, st.size, st.alias] for st in statics[image]]
        layout = list(elf.load_layout()) if image.startswith("emi/") else [0, 0, 0, 0]
        out[image] = {"functions": sorted(rows), "layout": layout}
    write_if_changed(path, json.dumps(out) + "\n")


def resolve_fixes(units: list[dict], path: Path, no_dse: Path) -> tuple[dict[str, Fix], set[str]]:
    """The keyed shim entries and the -fno-dse unit list, as {unit file: Fix} and {unit file}."""
    keys = [line.strip() for line in no_dse.read_text().splitlines()]
    keys = [k for k in keys if k and not k.startswith("#")]
    wanted = {k.split(":")[0] for k in keys}
    if path.exists():
        wanted |= {k.split(":")[0] for k in tomllib.loads(path.read_text())}
    by_key = key_units(units, wanted)
    if gone := [k for k in keys if k not in by_key]:
        sys.exit(f"gen_image: {no_dse}: no unit defines {', '.join(gone)}; the decomp moved on")
    return read_unit_fixes(path, by_key), {by_key[k]["file"] for k in keys}


def cmd_units(args: argparse.Namespace) -> None:
    """Configure step: the game's unit groups for Meson, the shim headers, the probe record.

    One output line per group of units that share a compile line: `name|image|args|files`
    (args and files `;`-joined). Reads the compile database and the units' own objects; compiles
    nothing, so it costs the same however many units the decomp has.
    """
    decomp = args.decomp.resolve()
    units = load_units(decomp)
    fixes, no_dse = resolve_fixes(units, args.unit_fixes, args.no_dse_units)
    sdk = sdk_names(decomp)
    units = [u for u in units if not (u["image"] in args.image and is_sdk_unit(u, sdk))]
    ranges = sdk_ranges(decomp, args.image)
    statics = [
        st
        for image in args.image
        for st in resident_statics.find(Elf32(image_elf(decomp, image)), ranges)
    ]
    aliases = resident_statics.write_headers(statics, args.gen / "statics", decomp)
    groups: dict[tuple, list[str]] = {}
    for u in units:
        if u["image"] not in args.image and not args.overlays:
            continue
        opts: list[str] = []
        fix = fixes.get(u["file"])
        if fix:
            opts += fix.args(
                args.unit_fixes.parent, args.gen / "unit_fixes", [Path(i) for i in u["includes"]]
            )
        opts += aliases.get(u["file"], [])
        if u["file"] in no_dse:
            opts += NO_DSE_FLAGS
        incs = [f"-I{i}" for i in u["includes"]]
        groups.setdefault((u["image"], tuple(incs + opts)), []).append(u["file"])
    names: dict[str, int] = {}
    lines = []
    for (image, opts), files in sorted(groups.items()):
        base = "ov_" + image.replace("/", "_") if image not in args.image else "resident"
        n = names[base] = names.get(base, 0) + 1
        lines.append(f"{base}_{n}|{image}|{';'.join(opts)}|{';'.join(files)}")
    deps = [image_elf(decomp, i) for i in args.image]
    deps.append(decomp / "config" / "sdk" / "library-units.jsonl")
    deps += sorted((decomp / "config" / "symbols").glob("*.toml"))
    lines += [f"DEP|{d}" for d in deps]
    lines += [
        f"OVERLAY|{i}|{overlay_prefix(i)}|{image_elf(decomp, i)}"
        for i in sorted({u["image"] for u in units} - set(args.image))
        if args.overlays
    ]
    write_if_changed(args.gen / "units.txt", "\n".join(lines) + "\n")
    write_if_changed(
        args.gen / "probe.json",
        json.dumps({"decomp": decomp.as_posix(), "shimmed": sorted(fixes)}),
    )
    sys.stdout.write("\n".join(lines) + "\n")


def image_elf(decomp: Path, image: str) -> Path:
    return decomp / "build" / "meson" / (image.replace("/", "+") + ".elf")


def cmd_tables(args: argparse.Namespace) -> None:
    """Build step: the resident address script, dispatch entries and SDK names."""
    decomp = args.decomp.resolve()
    sdk = sdk_names(decomp)
    data, funcs = symbol_rows(decomp, args.image, sdk)
    ranges = sdk_ranges(decomp, args.image)
    statics = {
        image: resident_statics.find(Elf32(image_elf(decomp, image)), ranges)
        for image in args.image
    }
    provided = funcs | {st.alias: st.address for rows in statics.values() for st in rows}
    write_if_changed(args.sdk_out, "".join(f"{n}\n" for n in sorted(sdk)))
    write_ld(args.ld_out, data, provided, address_names(decomp), args.sym_prefix)
    write_entries(args.entries_out, decomp, args.image, funcs, ranges, statics)


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    sub = ap.add_subparsers(dest="command", required=True)
    for name, fn in (("units", cmd_units), ("tables", cmd_tables)):
        p = sub.add_parser(name, help=fn.__doc__.splitlines()[0])
        p.set_defaults(fn=fn)
        p.add_argument("--decomp", type=Path, required=True)
        p.add_argument("--image", action="append", required=True)
    u = sub.choices["units"]
    u.add_argument("--gen", type=Path, required=True)
    u.add_argument("--overlays", action="store_true")
    u.add_argument("--unit-fixes", type=Path, required=True)
    u.add_argument("--no-dse-units", type=Path, required=True)
    t = sub.choices["tables"]
    t.add_argument("--sym-prefix", default="")
    t.add_argument("--ld-out", type=Path, required=True)
    t.add_argument("--entries-out", type=Path, required=True)
    t.add_argument("--sdk-out", type=Path, required=True)
    args = ap.parse_args()
    args.fn(args)


if __name__ == "__main__":
    main()
