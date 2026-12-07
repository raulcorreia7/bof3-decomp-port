#!/usr/bin/env python3
"""The hack budget: every mechanism the port needs beyond compiling the game and linking PsyZ.

Counts what the build and the last slice run can measure (unit shims, renames, retail-layout entry
points, stubs, low reads, dropped units) and writes one Markdown table between the `hacks` markers
in docs/status.md.

    tools/hacks.py --build build/meson [--log build/meson/cue.log] [--write docs/status.md]
"""

from __future__ import annotations

import argparse
import re
import subprocess
import sys
from dataclasses import dataclass
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from unit_fixes import KINDS, read  # noqa: E402

ROOT = Path(__file__).resolve().parent.parent
PATCHED = re.compile(r"^\+\+\+ b/(\S+)", re.M)
BEGIN = "<!-- hacks:begin (tools/hacks.py writes this table) -->"
END = "<!-- hacks:end -->"
STUB = re.compile(r'bof3::Stub\("([^"]+)"\)')
LOW_READ = re.compile(r"low-RAM access 0x([0-9A-F]+) at host 0x([0-9A-F]+)")
SDK_OBJECTS = "src/sdk/libbof3_sdk.a.p"

# Why each unit-shim kind exists and what removes it.
UNIT_SHIMS = {
    "declare": (
        "a call before the unit's `static` definition (an implicit `int f()` in C89)",
        "the decomp's linkage work: a prototype ahead of first use",
    ),
    "declare_first": (
        "a header's inline body calls a `static` the unit defines later",
        "the decomp declares it in that header",
    ),
    "hide": (
        "the unit redeclares a header's name with another type or qualifier",
        "one declaration in the decomp",
    ),
    "hide_in": (
        "two headers disagree (a matching-only `volatile` view against the plain one)",
        "the decomp keeps the matching view under `#if defined(MATCHING)`",
    ),
    "includes": (
        "a header forced in first so a hidden name keeps its prototype",
        "goes with its `hide`",
    ),
    "lvalue": (
        "a cast view macro assigned through (cast as lvalue, a gcc 2.7 extension)",
        "the decomp's macro gives a dereferenced pointer: `(*(T*)&(X))`",
    ),
    "defines": ("a macro the unit needs on its command line", "the decomp defines it"),
}

# What each stub should do, from the PsyQ library documentation.
STUB_DUTIES = {
    "Exec (logo movie skipped)": "run LOGO.EXE (the logo movie) as a native module, then return",
    "SsSepSetDecrescendo": "fade one SEP sequence's volume down over a number of ticks",
    "SsSetRVol": "set the SPU reverb depth (left, right)",
    "SeAutoVol": "ramp a sound effect's volume over time",
}


@dataclass
class Row:
    kind: str
    count: str
    why: str
    zero: str


def unit_shim_rows() -> list[Row]:
    fixes = read(ROOT / "src" / "game" / "unit_fixes.toml").values()
    rows = []
    for kind in KINDS:
        n = sum(len(getattr(f, kind)) for f in fixes)
        if n:
            why, zero = UNIT_SHIMS[kind]
            rows.append(Row(f"unit shim: `{kind}`", str(n), why, zero))
    hand = sorted(p.name for p in (ROOT / "src" / "game" / "unit_fixes").glob("*.h"))
    if hand:
        rows.append(
            Row(
                "hand-written unit shim header",
                str(len(hand)),
                f"`{', '.join(hand)}`: a unit-local view the generator cannot express",
                "the decomp gives the name one declaration per byte width",
            )
        )
    return rows


def defined_functions(build: Path, name: str) -> list[str]:
    obj = build / SDK_OBJECTS / f"{name}.cpp.o"
    if not obj.exists():
        return []
    out = subprocess.run(["nm", "-g", "--defined-only", str(obj)], capture_output=True, text=True)
    names = [line.split()[2] for line in out.stdout.splitlines() if line.split()[1:2] == ["T"]]
    return [n for n in names if not n.startswith(("_Z", "__x86", "mco_", "_mco"))]


def sdk_rows(build: Path) -> list[Row]:
    renames = [
        line
        for line in (ROOT / "src" / "sdk" / "psyz_renames.txt").read_text().splitlines()
        if line.strip() and not line.startswith("#")
    ]
    gpu = defined_functions(build, "gpu") + defined_functions(build, "gpu_primitives")
    stubs = STUB.findall((ROOT / "src" / "sdk" / "missing.cpp").read_text())
    served = [
        n
        for n in defined_functions(build, "missing") + defined_functions(build, "kernel")
        if n not in {"Exec", "SsSepSetDecrescendo", "SsSetRVol", "SeAutoVol"}
    ] + defined_functions(build, "cd")
    return [
        Row(
            "PsyZ names renamed in its archive",
            str(len(renames)),
            "PsyZ's GPU records are wider than PsyQ 3.7's; its versions move to `psyz_*`",
            "PsyZ serves PsyQ 3.7 layouts (upstream, with the owner's go)",
        ),
        Row(
            "SDK entry on retail layouts (struct-width bridge)",
            str(len(gpu)),
            "packets, ordering tables and DRAWENV in the game's 32-bit layout",
            "as above; then these files go",
        ),
        Row(
            "SDK entry PsyZ lacks, served by the port",
            str(len(served)),
            ", ".join(f"`{n}`" for n in sorted(served)),
            "upstream each to PsyZ",
        ),
        *[
            Row(
                f"stub: `{s}`",
                "1",
                f"should {STUB_DUTIES.get(s, 'do what PsyQ documents')}; logs once when hit",
                "implement it",
            )
            for s in stubs
        ],
    ]


def low_read_rows(build: Path, log: Path | None) -> list[Row]:
    if not log or not log.exists():
        return [Row("fault handler: low reads", "?", "no slice log given", "")]
    sites = sorted(set(LOW_READ.findall(log.read_text(errors="replace"))))
    rows = []
    for address, pc in sites:
        out = subprocess.run(
            ["addr2line", "-f", "-s", "-e", str(build / "bof3"), f"0x{pc}"],
            capture_output=True,
            text=True,
        ).stdout.split()
        where = f"`{out[0]}` ({out[1]})" if len(out) == 2 else f"host 0x{pc}"
        rows.append(
            Row(
                "fault handler: low read",
                "1",
                f"{where} reads 0x{address} (kernel RAM on the PS1); the host cannot map the "
                "first 64 KB, so the access runs once on the KSEG0 copy",
                "stays while retail reads kernel RAM through a null pointer",
            )
        )
    return rows or [Row("fault handler: low reads", "0", "none on the route", "")]


def dropped_rows(build: Path) -> list[Row]:
    patched = {
        t for p in (ROOT / "patches").glob("*.patch") for t in PATCHED.findall(p.read_text())
    }
    unfixed = [
        line
        for line in (
            (build / "src" / "game" / "unfixed.tsv").read_text().splitlines()
            if (build / "src" / "game" / "unfixed.tsv").exists()
            else []
        )
        if line.split("\t")[0] not in patched
    ]
    return [
        Row(
            "unit the port cannot build",
            "1",
            f"`{line.split(chr(9))[0]}`: {line.split(chr(9))[1]}",
            "the decomp change in DECOMP-FIXES.md",
        )
        for line in unfixed
    ]


def generated_rows(build: Path) -> list[Row]:
    """Port patches to game units and the resident statics' aliases."""
    patches = sorted((ROOT / "patches").glob("*.patch"))
    statics = sum(
        h.read_text().count(".globl") for h in (build / "src" / "game" / "statics").glob("*.h")
    )
    return [
        Row(
            "port patch to a game unit (`patches/`)",
            str(len(patches)),
            ", ".join(f"`{p.name}`" for p in patches) or "none",
            "each header names the decomp change that drops it",
        ),
        Row(
            "resident static aliased (`bof3_static_<ADDR>`)",
            str(statics),
            "a retail table points at a `static` of the executable or GAME.EMI #0",
            "stays: the alias is how the image table names a file-local function",
        ),
    ]


FIXED_ROWS = [
    Row(
        "compiler switches that keep the PS1 meaning",
        "4",
        "`-fno-aggressive-loop-optimizations`: retail loops index past a declared size "
        "(`tools/survey.py bounds` lists the sites); `-fno-isolate-erroneous-paths-dereference`; "
        "`-fno-tree-dse -fno-dse` on the 49 units of `src/game/inside_object_units.txt` only: stores "
        "through a name declared inside a larger object (`Game_PlaceParty`, `&D_80145EC8 - 1` in "
        "`g_Game`) are deleted otherwise",
        "the decomp declares the retail sizes and one object per retail object",
    ),
    Row(
        "fault handler: call before install",
        "1 mechanism",
        "a call reaching an image the EMI hook has not installed; never hit to frame 3000",
        "deleted once the lockstep routes show it is never hit",
    ),
    Row(
        "thunk traps (`int3` after each entry thunk)",
        "1 mechanism",
        "stops a jump into the middle of a function or a call with no native body, by name",
        "stays as a diagnostic; never hit on a passing route",
    ),
    Row(
        "fixed-address memory (RAM, scratchpad)",
        "2 mappings",
        "retail data holds absolute PS1 pointers",
        "inherent to the 32-bit host form; `docs/architecture.md` has the later forms",
    ),
    Row(
        "prelude macro (`KERNEL_RAM` to KSEG0)",
        "1",
        "the kernel block's physical address is in the host's unmappable first 64 KB",
        "the decomp's `KERNEL_RAM` uses KSEG0",
    ),
    Row(
        "kernel RAM seeded (TCB table pointer)",
        "1",
        "the game reads the BIOS's thread table pointer",
        "stays: it is BIOS state, not game code",
    ),
    Row(
        "overlay statics globalised (objcopy prefix)",
        "1 mechanism",
        "a retail table may point at a `static` function; static data sits at its PS1 address "
        "(tools/static_data.py); overlays share names",
        "stays: it is how one binary holds 412 overlays",
    ),
    Row(
        "patches to third-party code",
        "0",
        "PsyZ, SDL3, toml++ and minicoro are used at their pinned commits",
        "",
    ),
    Row(
        "environment",
        "3",
        "i686 multilib toolchain; uv for the pinned formatters; a decomp "
        "checkout built at the same commit (its `build/meson` ELFs)",
        "`make doctor` checks them",
    ),
]


def table(rows: list[Row]) -> str:
    lines = ["| kind | count | why it exists | how it goes to zero |", "| --- | --: | --- | --- |"]
    lines += [f"| {r.kind} | {r.count} | {r.why} | {r.zero} |" for r in rows]
    return "\n".join(lines)


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--build", type=Path, required=True)
    ap.add_argument("--log", type=Path, help="a slice log, for the low reads on the route")
    ap.add_argument("--write", type=Path, help="replace the table in this Markdown file")
    args = ap.parse_args()

    rows = unit_shim_rows() + sdk_rows(args.build) + low_read_rows(args.build, args.log)
    rows += dropped_rows(args.build) + generated_rows(args.build) + FIXED_ROWS
    text = table(rows)
    if not args.write:
        print(text)
        return

    doc = args.write.read_text()
    start, end = doc.index(BEGIN) + len(BEGIN), doc.index(END)
    args.write.write_text(doc[:start] + "\n\n" + text + "\n\n" + doc[end:])
    print(f"hacks: {len(rows)} rows -> {args.write}")


if __name__ == "__main__":
    main()
