"""Identify a game unit by what it defines, never by where the decomp keeps it.

A unit's key is `<image id>:<its first global function>` (a static-only unit: its first
function), read from the unit's object file in the decomp's build. The decomp renames its
folders; the image ids and function names stay.
"""

from __future__ import annotations

import sys
from pathlib import Path

from elf32 import STB_GLOBAL, STT_FUNC, STT_OBJECT, Elf32


def unit_key(unit: dict) -> str:
    elf = Elf32(Path(unit["object"]))
    syms = [
        s
        for s in elf.symbols
        if s.type in (0, STT_FUNC, STT_OBJECT)
        and 0 < s.shndx < len(elf.sections)
        and s.name
        and not s.name.startswith(("__gnu", "LM", "gcc2"))
    ]
    if not syms:
        sys.exit(f"unit_keys: {unit['object']} defines no name; key it by hand")
    syms.sort(key=lambda s: (s.bind != STB_GLOBAL, s.type != STT_FUNC, s.name))
    funcs = syms
    return f"{unit['image']}:{funcs[0].name}"


def key_units(units: list[dict], wanted_images: set[str]) -> dict[str, dict]:
    """key -> unit, for the units of the images that have a keyed entry."""
    out: dict[str, dict] = {}
    for u in units:
        if u["image"] in wanted_images:
            out[unit_key(u)] = u
    return out
