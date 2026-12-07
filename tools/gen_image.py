#!/usr/bin/env python3
"""Generate the build inputs for program images linked into one native binary.

For the resident images named with --image it writes:

- a CMake file listing the game C units (from the decomp's compile database) with
  each unit's include folders, minus the units that do not compile (--probe); with
  --overlays, one `bof3_add_overlay()` call per other image, which `tools/prefix_image.py`
  gives its own namespace at build time;
- a linker script that pins every global the images own to its PS1 address
  (`NAME = 0x...;`, which overrides the native definition, so game data lives in the
  retail bytes the platform loads), and `PROVIDE`s every game function at its PS1
  address, so a function with no native body (a dropped unit) still links and a call to
  it reaches the dispatcher;
- the resident functions' dispatch entries (`tools/gen_dispatch.py` merges them).

SDK names (PsyQ headers, SDK units, symbol rows sourced to a PsyQ library) are left
out: PsyZ and the shim define them natively.

    tools/gen_image.py --decomp ../bof3/decomp --image exe/slus_004_22 --image emi/etc/game/00 \
        --cmake-out build/gen/exe_units.cmake --ld-out build/gen/exe.ld
"""

from __future__ import annotations

import argparse
import json
import re
import shlex
import subprocess
import sys
import tomllib
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import patches  # noqa: E402
import resident_statics  # noqa: E402
from elf32 import SHN_ABS, STT_FUNC, STT_OBJECT, Elf32  # noqa: E402
from unit_fixes import Fix  # noqa: E402
from unit_fixes import read as read_unit_fixes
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


def read_unit_list(path: Path | None, decomp: Path) -> list[str]:
    """The units listed in `path` (decomp-relative, # comments) as absolute paths; each must exist."""
    if path is None:
        return []
    units = [
        line.strip()
        for line in path.read_text().splitlines()
        if line.strip() and not line.startswith("#")
    ]
    if gone := [u for u in units if not (decomp / u).is_file()]:
        sys.exit(f"gen_image: {path}: no longer in the decomp: {', '.join(gone)}")
    return [str(decomp / u) for u in units]


def write_if_changed(path: Path, text: str) -> None:
    if not path.exists() or path.read_text() != text:
        path.write_text(text)


def write_cmake(
    path: Path,
    var: str,
    units: list[dict],
    overlays: dict[str, list[dict]],
    decomp: Path,
    shimmed: dict[str, list[str]],
) -> None:
    lines = ["# Generated by tools/gen_image.py; never edit.", f"set({var}"]
    for u in units:
        lines.append(f'    "{u.get("compile", u["file"])}"')
    lines.append(")")
    for image, ounits in sorted(overlays.items()):
        elf = (decomp / "build" / "meson" / (image.replace("/", "+") + ".elf")).as_posix()
        lines.append(f'bof3_add_overlay("{image}" {overlay_prefix(image)} "{elf}"')
        lines += [f'    "{u.get("compile", u["file"])}"' for u in ounits]
        lines.append(")")
    for u in units + [u for ounits in overlays.values() for u in ounits]:
        incs = ";".join(u["includes"])
        fix = ";".join(shimmed.get(u["file"], []))
        extra = f' COMPILE_OPTIONS "{fix}"' if fix else ""
        lines.append(
            f'set_source_files_properties("{u.get("compile", u["file"])}" PROPERTIES '
            f'INCLUDE_DIRECTORIES "{incs}"{extra})'
        )
    write_if_changed(path, "\n".join(lines) + "\n")


def probe(
    units: list[dict],
    cc: list[str],
    flags: list[str],
    fixes: dict[str, Fix],
    gen_dir: Path,
    toml_dir: Path,
) -> tuple[set[str], dict[str, list[str]]]:
    """(units that do not compile, the shim arguments of those that need their entry)."""

    def compiles(u: dict, extra: list[str]) -> bool:
        cmd = cc + [f"-I{i}" for i in u["includes"]] + flags + extra  # CMake's order
        unit = u.get("compile", u["file"])
        return subprocess.run(cmd + ["-fsyntax-only", unit], capture_output=True).returncode == 0

    def check(u: dict) -> tuple[bool, list[str]]:
        if compiles(u, []):
            if u["file"] in fixes:
                print(
                    f"gen_image: {u['file']} builds without its entry in unit_fixes.toml; delete the entry",
                    file=sys.stderr,
                )
            return True, []
        fix = fixes.get(u["file"])
        if fix is None:
            return False, []
        extra = fix.args(toml_dir, gen_dir, [Path(i) for i in u["includes"]])
        return compiles(u, extra), extra

    with ThreadPoolExecutor(6) as pool:
        results = list(pool.map(check, units))
    dropped = {u["file"] for u, (ok, _) in zip(units, results, strict=False) if not ok}
    shimmed = {
        u["file"]: extra for u, (ok, extra) in zip(units, results, strict=False) if ok and extra
    }
    return dropped, shimmed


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


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--decomp", type=Path, required=True)
    ap.add_argument("--image", action="append", required=True)
    ap.add_argument("--var", default="BOF3_GAME_UNITS")
    ap.add_argument("--cmake-out", type=Path, required=True)
    ap.add_argument("--ld-out", type=Path, required=True)
    ap.add_argument(
        "--entries-out", type=Path, required=True, help="the resident functions' dispatch entries"
    )
    ap.add_argument(
        "--sdk-out", type=Path, help="the SDK names (PsyZ and the shim define them natively)"
    )
    ap.add_argument(
        "--overlays", action="store_true", help="also emit every other image with C as an overlay"
    )
    ap.add_argument(
        "--probe-cc", help="compiler command to drop units that do not compile, e.g. 'gcc -m32'"
    )
    ap.add_argument("--probe-flags", default="", help="the game's compile flags, shell-quoted")
    ap.add_argument(
        "--probe-flag",
        action="append",
        default=[],
        help="single compile flag for the probe (repeatable, safe for paths with spaces)",
    )
    ap.add_argument(
        "--sym-prefix",
        default="",
        help="target C symbol prefix in linker scripts (e.g. '_' on 32-bit Windows)",
    )
    ap.add_argument(
        "--unit-fixes", type=Path, help="temporary per-unit bridges (cmake/unit_fixes.toml)"
    )
    ap.add_argument("--probe-report", type=Path, help="where to list the units the probe dropped")
    ap.add_argument(
        "--no-dse-units",
        type=Path,
        help="units built with -fno-tree-dse -fno-dse (cmake/inside_object_units.txt)",
    )
    args = ap.parse_args()
    decomp = args.decomp.resolve()

    all_units = load_units(decomp)
    patched_dir = args.cmake_out.parent / "patched"
    patched = patches.apply(decomp, ROOT / "patches", patched_dir)
    patches.redirect(all_units, patched, patched_dir)
    unit_fixes = read_unit_fixes(args.unit_fixes, decomp)
    if not args.overlays:
        all_units = [u for u in all_units if u["image"] in args.image]
    dropped: set[str] = set()
    shimmed: dict[str, list[str]] = {}
    if args.probe_cc:
        probe_cc = [args.probe_cc] if Path(args.probe_cc).is_file() else shlex.split(args.probe_cc)
        probe_flags = shlex.split(args.probe_flags) + args.probe_flag
        dropped, shimmed = probe(
            all_units,
            probe_cc,
            probe_flags,
            unit_fixes,
            args.cmake_out.parent / "unit_fixes",
            args.unit_fixes.parent if args.unit_fixes else Path(),
        )
        (args.cmake_out.parent / "probe.json").write_text(
            json.dumps(
                {
                    "decomp": decomp.as_posix(),
                    "cc": probe_cc,
                    "flags": probe_flags,
                    "units": [u for u in all_units if u["file"] in dropped],
                    "shimmed": sorted(shimmed),
                }
            )
        )
        if args.probe_report:
            args.probe_report.write_text(
                "".join(f"{Path(f).relative_to(decomp).as_posix()}\n" for f in sorted(dropped))
            )
    sdk = sdk_names(decomp)
    sdk_units = {u["file"] for u in all_units if u["image"] in args.image and is_sdk_unit(u, sdk)}
    kept_all = [u for u in all_units if u["file"] not in dropped | sdk_units]
    kept = [u for u in kept_all if u["image"] in args.image]
    overlays: dict[str, list[dict]] = {}
    for u in kept_all:
        if u["image"] not in args.image:
            overlays.setdefault(u["image"], []).append(u)
    data, funcs = symbol_rows(decomp, args.image, sdk)
    if args.sdk_out:
        write_if_changed(args.sdk_out, "".join(f"{n}\n" for n in sorted(sdk)))

    ranges = sdk_ranges(decomp, args.image)
    statics = {
        image: resident_statics.find(
            Elf32(decomp / "build" / "meson" / (image.replace("/", "+") + ".elf")), ranges
        )
        for image in args.image
    }
    kept_files = {u["file"] for u in kept}
    aliases = resident_statics.write_headers(
        [st for rows in statics.values() for st in rows if str(decomp / st.unit) in kept_files],
        args.cmake_out.parent / "statics",
        decomp,
    )
    options = {f: shimmed.get(f, []) + aliases.get(f, []) for f in set(shimmed) | set(aliases)}
    provided = funcs | {st.alias: st.address for rows in statics.values() for st in rows}

    for out in (args.cmake_out, args.ld_out, args.entries_out):
        out.parent.mkdir(parents=True, exist_ok=True)
    for unit in read_unit_list(args.no_dse_units, decomp):
        options.setdefault(unit, []).extend(NO_DSE_FLAGS)
    write_cmake(args.cmake_out, args.var, kept, overlays, decomp, options)
    write_ld(args.ld_out, data, provided, address_names(decomp), args.sym_prefix)
    write_entries(args.entries_out, decomp, args.image, funcs, ranges, statics)
    print(
        f"gen_image: resident {len(kept)} units, {len(data)} data symbols pinned, {len(funcs)} functions; "
        f"overlays {len(overlays)} images, {sum(map(len, overlays.values()))} units; "
        f"{len(dropped)} dropped by the probe, {len(shimmed)} built through a port-side shim; "
        f"{len(sdk_units)} SDK members left to PsyZ; "
        f"{sum(map(len, statics.values()))} resident statics aliased; {len(patched)} units patched"
    )


if __name__ == "__main__":
    main()
