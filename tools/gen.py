#!/usr/bin/env python3
"""Data-only Zelda64Recomp-style code & table generator for bof3-decomp-port."""

from __future__ import annotations

import argparse
import json
import re
import shutil
import subprocess
import sys
from collections.abc import Iterable
from collections.abc import Set as AbstractSet
from concurrent.futures import ThreadPoolExecutor
from dataclasses import dataclass
from pathlib import Path
from typing import Any

# =============================================================================
# Constants & Typed Models
# =============================================================================

ROOT = Path(__file__).resolve().parents[1]
SCHEMA_V1 = "bof3.port-manifest/v1"
RESIDENT_DEFAULT = frozenset({"exe/slus_004_22", "emi/etc/game/00"})
SDK_PREFIX = "src/engine/sdk/"
WINDOW_SLOT_BYTES = 0x400
CLANG_TIDY: tuple[str, ...] = ("uvx", "--quiet", "clang-tidy@20.1.0")

BSS_SLABS: tuple[tuple[int, int, str, int], ...] = (
    (0x80140000, 0x80149C00, "bof3_slus_bss_1", 0x9C00),
    (0x80183B78, 0x80195800, "bof3_slus_bss_2", 0x11C88),
    (0x80195800, 0x801CE400, "bof3_game_bss", 0x38C00),
    (0x801CE400, 0x801FF000, "bof3_overlay_bss", 0x30C00),
)


@dataclass(frozen=True, slots=True)
class Unit:
    key: str
    file: str
    includes: tuple[str, ...] = ()


@dataclass(frozen=True, slots=True)
class FuncEntry:
    addr: int
    size: int
    name: str


@dataclass(frozen=True, slots=True)
class DataEntry:
    addr: int
    name: str
    size: int = 0


@dataclass(frozen=True, slots=True)
class ImportEntry:
    addr: int
    name: str


@dataclass(frozen=True, slots=True)
class Subsegment:
    start: int
    end: int
    section: str
    name: str = ""


@dataclass(frozen=True, slots=True)
class PtrAlias:
    addr: int
    name: str


@dataclass(frozen=True, slots=True)
class Image:
    id: str
    disc_id: str
    load: int
    module_id: int
    code: tuple[int, int]
    funcs: tuple[FuncEntry, ...] = ()
    data: tuple[DataEntry, ...] = ()
    imports: tuple[ImportEntry, ...] = ()
    units: tuple[Unit, ...] = ()
    subsegments: tuple[Subsegment, ...] = ()
    ptr_aliases: tuple[PtrAlias, ...] = ()


@dataclass(frozen=True, slots=True)
class GrownLayout:
    addr: int
    size: int
    type: str
    kind: str = ""
    dims: tuple[int, ...] = ()
    elem_size: int = 0
    fields: tuple[tuple[int, str], ...] = ()


@dataclass(frozen=True, slots=True)
class ManifestAlias:
    addr: int
    symbol: str
    parent: str = ""
    field: str = ""


@dataclass(frozen=True, slots=True)
class Manifest:
    schema: str
    sdk_names: frozenset[str]
    images: tuple[Image, ...]
    grown_struct_layouts: dict[str, GrownLayout]
    aliases: tuple[ManifestAlias, ...]
    addr_data_symbols: tuple[tuple[int, str], ...]
    code_trampolines: tuple[tuple[int, str], ...]


@dataclass(frozen=True, slots=True)
class UnitSymbols:
    ext_fns: frozenset[str]
    ext_vars: frozenset[str]
    static_fns: frozenset[str]
    static_vars: frozenset[str]
    undefs: frozenset[str]
    idents: frozenset[str]
    ptr_arrays: frozenset[str] = frozenset()

    @property
    def all_vars(self) -> frozenset[str]:
        return self.ext_vars | self.static_vars

    @property
    def ext_defined(self) -> frozenset[str]:
        return self.ext_fns | self.ext_vars


@dataclass(frozen=True, slots=True)
class DataSpan:
    start: int
    end: int
    parent: str


@dataclass(frozen=True, slots=True)
class AliasSpec:
    sym: str
    parent: str
    offset: int | str
    is_global: bool = True
    parent_c_name: str | None = None


def write_if_changed(path: Path, text: str) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    if not path.is_file() or path.read_text() != text:
        path.write_text(text)


def overlay_prefix(img_id: str) -> str:
    slug = img_id.removeprefix("emi/").replace("/", "_")
    return f"ov_{slug}__"


def _parse_image(raw: dict[str, Any]) -> Image:
    load = int(raw.get("load", 0))
    raw_code = raw.get("code")
    code = (int(raw_code[0]), int(raw_code[1])) if raw_code else (load, load)
    return Image(
        id=str(raw["id"]),
        disc_id=str(raw.get("disc_id", "")),
        load=load,
        module_id=int(raw.get("module_id") or 0),
        code=code,
        funcs=tuple(FuncEntry(int(r[0]), int(r[1]), str(r[2])) for r in raw.get("funcs", [])),
        data=tuple(
            DataEntry(int(r[0]), str(r[1]), int(r[2]) if len(r) > 2 else 0)
            for r in raw.get("data", [])
        ),
        imports=tuple(ImportEntry(int(r[0]), str(r[1])) for r in raw.get("imports", [])),
        units=tuple(
            Unit(str(u["key"]), str(u["file"]), tuple(str(i) for i in u.get("includes", [])))
            for u in raw.get("units", [])
        ),
        subsegments=tuple(
            Subsegment(int(s[0]), int(s[1]), str(s[2]), str(s[3]) if len(s) > 3 else "")
            for s in raw.get("subsegments", [])
        ),
        ptr_aliases=tuple(
            PtrAlias(int(r[0]), str(r[1])) for r in raw.get("ptr_aliases", []) if len(r) >= 2
        ),
    )


def _parse_grown_layout(raw: dict[str, Any]) -> GrownLayout:
    return GrownLayout(
        addr=int(raw["addr"]),
        size=int(raw["size"]),
        type=str(raw["type"]),
        kind=str(raw.get("kind", "")),
        dims=tuple(int(d) for d in raw.get("dims", [])),
        elem_size=int(raw.get("elem_size", 0)),
        fields=tuple((int(fo), str(fn)) for fo, fn in raw.get("fields", [])),
    )


def load_manifest(decomp: Path) -> Manifest:
    path = decomp.resolve() / "exports" / "port_manifest.json"
    if not path.is_file():
        sys.exit(f"missing {path}; run decomp manifest export first")
    data: dict[str, Any] = json.loads(path.read_text())
    if data.get("schema") != SCHEMA_V1:
        sys.exit(f"{path}: expected schema {SCHEMA_V1!r}, got {data.get('schema')!r}")
    layouts = {
        str(k): _parse_grown_layout(v) for k, v in data.get("grown_struct_layouts", {}).items()
    }
    aliases = tuple(
        ManifestAlias(
            addr=int(info["addr"]),
            symbol=str(info["symbol"]),
            parent=str(info.get("parent", "")),
            field=str(info.get("field", "")),
        )
        for info in sorted(
            data.get("aliases", {}).values(),
            key=lambda r: (int(r["addr"]), str(r["symbol"])),
        )
    )
    return Manifest(
        schema=str(data["schema"]),
        sdk_names=frozenset(str(s) for s in data.get("sdk_names", [])),
        images=tuple(_parse_image(img) for img in data.get("images", [])),
        grown_struct_layouts=layouts,
        aliases=aliases,
        addr_data_symbols=tuple(
            (int(addr_raw), str(sym)) for addr_raw, sym in data.get("addr_data_symbols", [])
        ),
        code_trampolines=tuple(
            (int(addr_raw), str(fn)) for addr_raw, fn in data.get("code_trampolines", [])
        ),
    )


def sdk_names(decomp: Path, manifest: Manifest) -> set[str]:
    names = set(manifest.sdk_names)
    for psyq_dir in (ROOT / "src" / "psx" / "psyq", decomp / "include" / "psyq"):
        if psyq_dir.is_dir():
            for h in psyq_dir.rglob("*.h"):
                names.update(PROTO_RE.findall(h.read_text(errors="replace")))
    return names


# =============================================================================
# C Source Scanner (Always Comment-Stripped)
# =============================================================================

IDENT_RE = re.compile(r"\b[A-Za-z_][A-Za-z0-9_]*\b")
PROTO_RE = re.compile(r"\b([A-Za-z_]\w*)\s*\(")
FUNC_ADDR_RE = re.compile(r"^func_([0-9A-Fa-f]{8})$")
DATA_ADDR_RE = re.compile(r"^D_([0-9A-Fa-f]{8})$")
GAP_ADDR_RE = re.compile(r"^(?:D_|s_gap_)([0-9A-Fa-f]{8})$")
COMMENT_RE = re.compile(r"/\*.*?\*/|//[^\n]*", re.S)
STATIC_FN_RE = re.compile(
    r"(?m)^(?:MATCH\s+|NON_MATCHING\s+)?static\s+[^;={}()]+?\b([A-Za-z_]\w*)\s*\([^;{}]*\)\s*[\{;]"
)
STATIC_VAR_RE = re.compile(
    r"(?m)^static\s+(?:(?:const|volatile|struct)\s+)*[A-Za-z_][A-Za-z0-9_\s\*]*?\b([A-Za-z_]\w*)\s*"
    r"(?:\[[^;{}]*\])*\s*(?:ALIGNED\([^)]*\)\s*)?[=;]"
)
UNDEF_RE = re.compile(r"(?m)^#undef\s+([A-Za-z_]\w*)\b")
EXT_VAR_RE = re.compile(
    r"(?m)^(?!\s*(?:static|extern|typedef|union|enum|#|return|if|for|while|switch|case|default)\b)"
    r"(?:(?:const|volatile|struct)\s+)*[A-Za-z_][A-Za-z0-9_\s\*]*?\b([A-Za-z_]\w*)\s*"
    r"(?:\[[^;{}]*\])*\s*(?:ALIGNED\([^)]*\)\s*)?[=;]"
)
FN_PTR_VAR_RE = re.compile(
    r"(?m)^(?![ \t]|(?:static|extern|typedef)\b)[^;{}]*\(\s*\*\s*([A-Za-z_]\w*)\s*"
    r"(?:\[[^\]]*\])*\s*\)\s*\([^;{}]*\)\s*(?:ALIGNED\([^)]*\)\s*)?[=;]"
)
PTR_ARRAY_RE = re.compile(
    r"(?m)^(?!extern\b|typedef\b)(?:static\s+)?(?:(?:const|volatile|struct)\s+)*"
    r"(?:[A-Za-z_]\w*\s*(?:\*\s*(?:const\s+|volatile\s+)*)+|"
    r"(?:[A-Za-z0-9_]*Callback|[A-Za-z0-9_]*Handler|uptr|sptr|OT_TYPE|O_TAG)\s+)"
    r"([A-Za-z_]\w*)\s*\[[^;{}]*\]\s*(?:ALIGNED\([^)]*\)\s*)?[=;]"
)
FN_PTR_ARRAY_RE = re.compile(
    r"(?m)^(?!extern\b|typedef\b)(?:static\s+)?[^;{}]*\(\s*\*\s*([A-Za-z_]\w*)\s*"
    r"\[[^\]]*\]\s*\)\s*\([^;{}]*\)\s*(?:ALIGNED\([^)]*\)\s*)?[=;]"
)
EXT_FN_RE = re.compile(
    r"(?m)^(?:MATCH\s+|NON_MATCHING\s+)?(?!static\b|typedef\b|extern\b|return\b|if\b|for\b|while\b|switch\b)"
    r"[A-Za-z_][A-Za-z0-9_\s\*]*?\b([A-Za-z_]\w*)\s*\([^;{}]*\)\s*\{"
)
C_PROTO_RE = re.compile(
    r"(?m)^(?:extern\s+)?([A-Za-z_][A-Za-z0-9_\s\*]*?)\s*\b([A-Za-z_]\w*)\s*\(([^;{}]*)\)\s*;"
)
SPELLED_EXTRA_RE = re.compile(r"\b((?:SCENA16_)?D_([0-9A-Fa-f]{8})(?:_[A-Za-z0-9]+)?)\b")
DEFINE_RE = re.compile(r"(?m)^#define\s+([A-Za-z_]\w*)\b")

C_KW = frozenset(
    {
        "void",
        "char",
        "short",
        "int",
        "long",
        "signed",
        "unsigned",
        "float",
        "double",
        "const",
        "volatile",
        "struct",
    }
)
KNOWN_TYPES = frozenset(
    {
        "void",
        "char",
        "short",
        "int",
        "long",
        "signed",
        "unsigned",
        "float",
        "double",
        "s8",
        "u8",
        "s16",
        "u16",
        "s32",
        "u32",
        "s64",
        "u64",
        "sptr",
        "uptr",
        "size_t",
        "int8_t",
        "uint8_t",
        "int16_t",
        "uint16_t",
        "int32_t",
        "uint32_t",
        "intptr_t",
        "uintptr_t",
        "Actor",
        "AreaLoad",
        "BattleState",
        "BattleTurn",
        "BattleEventSlot",
        "BattleEffect",
        "Callback",
        "DVECTOR",
        "EnemyBattler",
        "GameState",
        "GfxFrame",
        "MATRIX",
        "MenuPanelTask",
        "MessageState",
        "OT_TYPE",
        "O_TAG",
        "P_TAG",
        "POLY_F4",
        "POLY_FT4",
        "POLY_G4",
        "POLY_GT4",
        "PanelSortItem",
        "PartyMember",
        "RECT",
        "SVECTOR",
        "SaveData",
        "ScriptState",
        "Thread",
        "VECTOR",
        "WorldMapPoint",
        "WorldMapRegion",
    }
)


def strip_comments(text: str) -> str:
    return COMMENT_RE.sub("", text)


def scan_identifiers(text: str) -> set[str]:
    return set(IDENT_RE.findall(strip_comments(text)))


def scan_spelled_data_syms(text: str) -> list[tuple[str, int]]:
    return [(sym, int(hex_a, 16)) for sym, hex_a in SPELLED_EXTRA_RE.findall(strip_comments(text))]


def scan_header_macros(path: Path) -> set[str]:
    return set(DEFINE_RE.findall(strip_comments(path.read_text(errors="replace"))))


def read_with_inc_c(path: Path, decomp_src: Path, seen: set[Path] | None = None) -> str:
    seen = seen if seen is not None else set()
    rp = path.resolve()
    if rp in seen or not rp.is_file():
        return ""
    seen.add(rp)
    txt = rp.read_text(errors="replace")
    extras: list[str] = []
    for inc in re.findall(r'(?m)^#include\s+"([^"]+\.inc\.c)"', txt):
        for cand in (rp.parent / inc, decomp_src / inc):
            if cand.is_file():
                extras.append(read_with_inc_c(cand, decomp_src, seen))
                break
    return txt + ("\n" + "\n".join(extras) if extras else "")


def scan_unit_symbols(path: Path, decomp_src: Path | None = None) -> UnitSymbols:
    raw = (
        read_with_inc_c(path, decomp_src)
        if decomp_src is not None
        else path.read_text(errors="replace")
    )
    txt = strip_comments(raw)
    static_fns = frozenset(STATIC_FN_RE.findall(txt))
    undefs = frozenset(UNDEF_RE.findall(txt))
    ext_fns = frozenset(n for n in EXT_FN_RE.findall(txt) if n not in static_fns and n not in C_KW)
    ext_vars = frozenset(
        n
        for n in (set(EXT_VAR_RE.findall(txt)) | set(FN_PTR_VAR_RE.findall(txt)))
        if n not in static_fns and n not in ext_fns and n not in C_KW
    )
    static_vars = frozenset(
        n
        for n in STATIC_VAR_RE.findall(txt)
        if n not in static_fns and n not in ext_fns and n not in C_KW
    )
    ptr_arrays = frozenset(
        n
        for n in (set(PTR_ARRAY_RE.findall(txt)) | set(FN_PTR_ARRAY_RE.findall(txt)))
        if n not in static_fns and n not in ext_fns and n not in C_KW
    )
    return UnitSymbols(
        ext_fns=ext_fns,
        ext_vars=ext_vars,
        static_fns=static_fns,
        static_vars=static_vars,
        undefs=undefs,
        idents=frozenset(IDENT_RE.findall(txt)),
        ptr_arrays=ptr_arrays,
    )


def collect_prototypes(decomp: Path) -> dict[str, tuple[str, str]]:
    protos: dict[str, tuple[str, str]] = {}
    for base in (decomp / "include", decomp / "src"):
        if not base.is_dir():
            continue
        for h in sorted(base.rglob("*.h")):
            txt = strip_comments(h.read_text(errors="replace"))
            for ret, name, params in C_PROTO_RE.findall(txt):
                ret_c = " ".join(ret.split())
                if any(k in ret_c.split() for k in ("typedef", "return", "else", "static")):
                    continue
                protos.setdefault(name, (ret_c, " ".join(params.split()) or "void"))
    return protos


def scan_area_id_constants(decomp: Path) -> dict[str, int]:
    out: dict[str, int] = {}
    inc_dir = decomp / "include"
    if not inc_dir.is_dir():
        return out
    for h in inc_dir.rglob("*.h"):
        txt = strip_comments(h.read_text(errors="replace"))
        for name, val in re.findall(r"\b(AREA_ID_\w+)\s*=\s*(0x[0-9A-Fa-f]+|\d+)", txt):
            out[name] = int(val, 0)
        for name, val in re.findall(r"#define\s+(AREA_ID_\w+)\s+(0x[0-9A-Fa-f]+|\d+)", txt):
            out[name] = int(val, 0)
    return out


# =============================================================================
# Cross-Platform Symbol Alias Emitter (ELF / COFF / Mach-O)
# =============================================================================


def format_alias_asm(
    sym: str, rhs: str, off: int, sym_prefix: str, is_global: bool = True
) -> list[str]:
    p = sym_prefix
    globl = f".globl {p}{sym}\\n" if is_global else ""
    if off == 0:
        return [f'__asm__("{globl}.set {p}{sym}, {rhs}\\n");']
    return [
        "#ifdef __APPLE__",
        f'__asm__("{globl}.alt_entry {p}{sym}\\n.set {p}{sym}, {rhs}\\n");',
        "#else",
        f'__asm__("{globl}.set {p}{sym}, {rhs}\\n");',
        "#endif",
    ]


def _filter_alias_specs(
    specs: Iterable[AliasSpec], defined_in_tu: AbstractSet[str]
) -> list[AliasSpec]:
    filtered: list[AliasSpec] = []
    seen_syms: set[str] = set()
    for spec in specs:
        if spec.sym == spec.parent or spec.sym in defined_in_tu or spec.sym in seen_syms:
            continue
        seen_syms.add(spec.sym)
        filtered.append(spec)
    return filtered


def _emit_anchor_lines(specs: list[AliasSpec]) -> list[str]:
    anchors: list[str] = []
    seen_parents: set[str] = set()
    for spec in specs:
        c_name = spec.parent_c_name if spec.parent_c_name is not None else spec.parent
        if c_name in seen_parents:
            continue
        seen_parents.add(c_name)
        anchors.append(
            f"static const void* const bof3_sub_anchor_{c_name} "
            f"__attribute__((used)) = (const void*)&{c_name};"
        )
    if not anchors:
        return []
    return [
        "#if defined(__GNUC__) || defined(__clang__)",
        *anchors,
        "#endif",
    ]


def _sub_alias_offset(parent: str, off: int, ptr_arrays: AbstractSet[str]) -> int | str:
    if parent in ptr_arrays and off > 0 and off % 4 == 0:
        return f"({off // 4}U * sizeof({parent}[0]))"
    return off


def emit_aliases(
    specs: Iterable[AliasSpec],
    *,
    sym_prefix: str = "",
    defined_in_tu: AbstractSet[str] = frozenset(),
    emit_anchors: bool = True,
) -> list[str]:
    valid = _filter_alias_specs(specs, defined_in_tu)
    if not valid:
        return []

    lines: list[str] = _emit_anchor_lines(valid) if emit_anchors else []
    p = sym_prefix
    expr_aliases: list[tuple[str, str, str, bool]] = []
    for spec in valid:
        if isinstance(spec.offset, int):
            rhs = (
                f"{p}{spec.parent}" if spec.offset == 0 else f"{p}{spec.parent} + 0x{spec.offset:X}"
            )
            lines.extend(format_alias_asm(spec.sym, rhs, spec.offset, p, is_global=spec.is_global))
        elif spec.offset == "0":
            lines.extend(
                format_alias_asm(spec.sym, f"{p}{spec.parent}", 0, p, is_global=spec.is_global)
            )
        else:
            expr_aliases.append((spec.sym, spec.parent, spec.offset, spec.is_global))

    if expr_aliases:
        lines += ["", "static __attribute__((used)) void bof3_emit_grown_aliases(void) {"]
        for sym, parent, expr, is_global in expr_aliases:
            globl = f".globl {p}{sym}\\n" if is_global else ""
            apple_asm = f"{globl}.alt_entry {p}{sym}\\n.set {p}{sym}, {p}{parent} + %c0\\n"
            other_asm = f"{globl}.set {p}{sym}, {p}{parent} + %c0\\n"
            lines += [
                "#ifdef __APPLE__",
                f'    __asm__("{apple_asm}" :: "i"({expr}));',
                "#else",
                f'    __asm__("{other_asm}" :: "i"({expr}));',
                "#endif",
            ]
        lines.append("}")
    return lines


def _subseg_end(sub_ends: list[tuple[int, int]], addr: int, fallback: int) -> int:
    for s0, s1 in sub_ends:
        if s0 <= addr < s1:
            return s1
    return fallback


def _single_symbol_subsegment_spans(
    img: Image,
    units: list[Unit],
    decomp: Path,
    unit_cache: dict[Path, UnitSymbols],
) -> dict[str, tuple[int, int]]:
    subseg_counts: dict[str, int] = {}
    for s in img.subsegments:
        subseg_counts[s.name] = subseg_counts.get(s.name, 0) + 1
    units_by_stem: dict[str, list[Unit]] = {}
    for u in units:
        units_by_stem.setdefault(Path(u.file).stem, []).append(u)
    inferred: dict[str, tuple[int, int]] = {}
    for s in img.subsegments:
        if s.section not in (".data", ".rodata", "data", "rodata") or s.end <= s.start:
            continue
        if subseg_counts.get(s.name, 0) != 1:
            continue
        matching = units_by_stem.get(s.name, [])
        if len(matching) != 1:
            continue
        syms = unit_cache[decomp / matching[0].file]
        if len(syms.all_vars) != 1 or syms.ext_fns or syms.static_fns:
            continue
        var = next(iter(syms.all_vars))
        inferred[var] = (s.start, s.end - s.start)
    return inferred


def _collect_defined_row_map(
    img: Image,
    all_defined: AbstractSet[str],
    is_res: bool,
    global_data_by_sym: dict[str, tuple[int, int]],
    inferred_subseg_rows: dict[str, tuple[int, int]] | None,
) -> dict[str, tuple[int, int]]:
    row_map: dict[str, tuple[int, int]] = {}
    for entry in img.data:
        prev = row_map.get(entry.name)
        if prev is None or entry.size > prev[1]:
            row_map[entry.name] = (entry.addr, entry.size)
    if is_res:
        for sym in all_defined:
            if sym in global_data_by_sym:
                ga, gsz = global_data_by_sym[sym]
                prev = row_map.get(sym)
                if prev is None or gsz > prev[1]:
                    row_map[sym] = (ga, gsz)
    for sym, pair in (inferred_subseg_rows or {}).items():
        if sym in all_defined:
            row_map.setdefault(sym, pair)
    for sym in all_defined:
        if sym not in row_map:
            m = GAP_ADDR_RE.match(sym)
            if m:
                row_map[sym] = (int(m.group(1), 16), 0)
    return row_map


def build_defined_spans(
    img: Image,
    all_defined: AbstractSet[str],
    is_res: bool,
    global_data_by_sym: dict[str, tuple[int, int]],
    inferred_subseg_rows: dict[str, tuple[int, int]] | None = None,
) -> tuple[list[tuple[int, str, int]], list[DataSpan]]:
    sub_ends = [
        (s.start, s.end)
        for s in img.subsegments
        if s.section in (".data", ".rodata", "data", "rodata")
    ]
    row_map = _collect_defined_row_map(
        img, all_defined, is_res, global_data_by_sym, inferred_subseg_rows
    )
    data_rows = sorted((a, s, sz) for s, (a, sz) in row_map.items())
    defined_rows = [(a, s, sz) for a, s, sz in data_rows if s in all_defined]
    spans: list[DataSpan] = []
    for idx, (addr, sym, sz) in enumerate(defined_rows):
        seg_end = _subseg_end(sub_ends, addr, 0)
        if sz == 0 and seg_end == 0:
            continue
        nxt = defined_rows[idx + 1][0] if idx + 1 < len(defined_rows) else seg_end
        end = min(nxt, seg_end) if sz == 0 else addr + sz
        if end > addr:
            spans.append(DataSpan(start=addr, end=end, parent=sym))
    return data_rows, spans


def partition_split_aliases(
    specs: Iterable[AliasSpec], split_var_map: dict[str, str]
) -> tuple[list[AliasSpec], dict[str, list[AliasSpec]]]:
    main_specs: list[AliasSpec] = []
    split_specs: dict[str, list[AliasSpec]] = {}
    for spec in specs:
        key = spec.parent_c_name if spec.parent_c_name is not None else spec.parent
        owner = split_var_map.get(key)
        if owner is not None:
            split_specs.setdefault(owner, []).append(spec)
        else:
            main_specs.append(spec)
    return main_specs, split_specs


# =============================================================================
# Units, Overlays & Window Bindings (`image units`)
# =============================================================================


def _find_area_var(decomp: Path, img: Image, addr: int, candidates: tuple[str, ...]) -> str | None:
    hit = next((r.name for r in img.data if r.addr == addr), None)
    if hit is not None:
        return hit
    txts = [strip_comments((decomp / u.file).read_text(errors="replace")) for u in img.units]
    for cand in candidates:
        pat = r"\bAreaLoad\s+g_AreaLoad\b" if cand == "g_AreaLoad" else rf"\b{cand}\b"
        if any(re.search(pat, t) for t in txts):
            return cand
    return None


def _add_window_binding(
    bindings: dict[str, list[tuple[str, str]]], img_id: str, win_sym: str, local_var: str
) -> None:
    lst = bindings.setdefault(img_id, [])
    if all(w != win_sym for w, _ in lst):
        lst.append((win_sym, local_var))


def _collect_area_load_windows(
    decomp: Path, area_imgs: dict[int, list[Image]], bindings: dict[str, list[tuple[str, str]]]
) -> None:
    a2 = decomp / "src/engine/slus/actor_owner_run_data_2.c"
    if not a2.is_file():
        return
    m_al = re.search(r"g_AreaLoads\[AREA_COUNT\]\s*=\s*\{([^}]+)\}", strip_comments(a2.read_text()))
    if not m_al:
        return
    for aid, sym in enumerate(re.findall(r"&(D_801[0-9A-Fa-f]+)", m_al.group(1))):
        addr = int(sym[2:], 16)
        for img in area_imgs.get(aid, []):
            hit = _find_area_var(decomp, img, addr, ("g_AreaLoad", sym))
            if hit is not None:
                _add_window_binding(bindings, img.id, sym, hit)
                break


def _collect_worldmap_windows(
    decomp: Path, area_imgs: dict[int, list[Image]], bindings: dict[str, list[tuple[str, str]]]
) -> None:
    d0 = decomp / "src/engine/game/00/data.c"
    if not d0.is_file():
        return
    area_ids = scan_area_id_constants(decomp)
    m_wm = re.search(
        r"g_WorldMapRegions\[WORLD_MAP_REGION_COUNT\]\s*=\s*\{(.*?)\n\};",
        strip_comments(d0.read_text()),
        re.S,
    )
    if not m_wm:
        return
    for sym, aid_name in re.findall(
        r"\{[^}]*&(D_801[0-9A-Fa-f]+)[^}]*\b(AREA_ID_\w+)\b", m_wm.group(1)
    ):
        aid = area_ids.get(aid_name)
        if aid is None:
            continue
        addr = int(sym[2:], 16)
        cands = ("g_AreaMapPoints", f"area{aid:03d}_13_payload", sym)
        for img in area_imgs.get(aid, []):
            hit = _find_area_var(decomp, img, addr, cands)
            if hit is not None:
                _add_window_binding(bindings, img.id, sym, hit)
                break


def _collect_window_bindings(decomp: Path, manifest: Manifest) -> dict[str, list[tuple[str, str]]]:
    area_imgs: dict[int, list[Image]] = {}
    for img in manifest.images:
        m = re.search(r"/area(\d{3})/", img.id)
        if m:
            area_imgs.setdefault(int(m.group(1)), []).append(img)
    bindings: dict[str, list[tuple[str, str]]] = {}
    _collect_area_load_windows(decomp, area_imgs, bindings)
    _collect_worldmap_windows(decomp, area_imgs, bindings)
    return bindings


def _candidate_sub_aliases(
    img: Image,
    data_rows: list[tuple[int, str, int]],
    all_defined: set[str],
    skip: set[str],
    img_refs: set[str],
    global_refs: set[str],
    is_res: bool,
    global_data_by_sym: dict[str, tuple[int, int]],
) -> dict[str, int]:
    cands: dict[str, int] = {}
    for sym in global_refs if is_res else img_refs:
        m = DATA_ADDR_RE.match(sym)
        if m and sym not in all_defined and sym not in skip:
            cands[sym] = int(m.group(1), 16)
    for addr, sym, _ in data_rows:
        if sym not in all_defined and sym not in skip and (is_res or sym in img_refs):
            cands.setdefault(sym, addr)
    if is_res:
        for sym, (addr, _) in global_data_by_sym.items():
            if sym not in all_defined and sym not in skip and sym in global_refs:
                cands.setdefault(sym, addr)
    for pa in img.ptr_aliases:
        if pa.name not in all_defined and pa.name not in skip:
            cands.setdefault(pa.name, pa.addr)
    return cands


def _build_global_data_map(manifest: Manifest) -> dict[str, tuple[int, int]]:
    global_data_by_sym: dict[str, tuple[int, int]] = {}
    for img in manifest.images:
        for entry in img.data:
            prev = global_data_by_sym.get(entry.name)
            if prev is None or entry.size > prev[1]:
                global_data_by_sym[entry.name] = (entry.addr, entry.size)
    return global_data_by_sym


def _collect_image_sub_aliases(
    decomp: Path,
    img: Image,
    is_res: bool,
    skip: set[str],
    global_refs: set[str],
    global_data_by_sym: dict[str, tuple[int, int]],
    unit_cache: dict[Path, UnitSymbols],
) -> tuple[list[tuple[str, str, int]], dict[str, list[tuple[str, str, int]]]]:
    units = [u for u in img.units if not u.key.startswith(SDK_PREFIX)]
    if not units:
        return [], {}
    unit_vars: dict[str, frozenset[str]] = {}
    all_defined: set[str] = set()
    img_refs: set[str] = set()
    for u in units:
        p = decomp / u.file
        syms = unit_cache[p]
        img_refs.update(syms.idents)
        unit_vars[p.as_posix()] = syms.all_vars
        all_defined.update(syms.all_vars)

    inferred_rows = _single_symbol_subsegment_spans(img, units, decomp, unit_cache)
    data_rows, spans = build_defined_spans(
        img, all_defined, is_res, global_data_by_sym, inferred_rows
    )
    if not spans:
        return [], {}
    cands = _candidate_sub_aliases(
        img, data_rows, all_defined, skip, img_refs, global_refs, is_res, global_data_by_sym
    )
    ov_list: list[tuple[str, str, int]] = []
    res_by_file: dict[str, list[tuple[str, str, int]]] = {}
    for sym, addr in sorted(cands.items()):
        for span in spans:
            if span.start <= addr < span.end and sym != span.parent:
                off = addr - span.start
                if is_res:
                    owner_f = next((fp for fp, ev in unit_vars.items() if span.parent in ev), None)
                    if owner_f is not None:
                        res_by_file.setdefault(owner_f, []).append((sym, span.parent, off))
                else:
                    ov_list.append((sym, span.parent, off))
                break
    return ov_list, res_by_file


def _collect_sub_aliases(
    decomp: Path,
    manifest: Manifest,
    res_set: set[str],
    window_syms: set[str],
    global_refs: set[str],
    sdk: set[str],
    unit_cache: dict[Path, UnitSymbols],
) -> tuple[dict[str, list[tuple[str, str, int]]], dict[str, dict[str, list[tuple[str, str, int]]]]]:
    ov_sub: dict[str, list[tuple[str, str, int]]] = {}
    res_sub: dict[str, dict[str, list[tuple[str, str, int]]]] = {}
    skip = window_syms | sdk | set(manifest.grown_struct_layouts)
    global_data_by_sym = _build_global_data_map(manifest)

    for img in manifest.images:
        if img.id == "exe/logo":
            continue
        ov_list, res_by_file = _collect_image_sub_aliases(
            decomp, img, img.id in res_set, skip, global_refs, global_data_by_sym, unit_cache
        )
        if ov_list:
            ov_sub[img.id] = ov_list
        if res_by_file:
            res_sub[img.id] = res_by_file
    return ov_sub, res_sub


def _needed_trampoline_map(
    manifest: Manifest,
    res_set: set[str],
    sdk: set[str],
    ext_called_ov_funcs: set[str] | None = None,
) -> dict[str, int]:
    res_funcs: set[str] = set()
    ov_funcs: dict[str, int] = {}
    ov_addrs: set[int] = set()
    for img in manifest.images:
        if img.id == "exe/logo":
            continue
        if img.id in res_set:
            res_funcs.update(fn.name for fn in img.funcs)
        else:
            for fn in img.funcs:
                ov_funcs.setdefault(fn.name, fn.addr)
                ov_addrs.add(fn.addr)

    blocked = res_funcs | sdk
    needed = {fn: addr for addr, fn in manifest.code_trampolines if fn not in blocked}
    for img in manifest.images:
        if img.id == "exe/logo":
            continue
        for imp in img.imports:
            if imp.name not in blocked and (imp.name in ov_funcs or imp.addr in ov_addrs):
                needed.setdefault(imp.name, imp.addr)
    for fn in ext_called_ov_funcs or ():
        if fn in blocked:
            continue
        if fn in ov_funcs:
            needed.setdefault(fn, ov_funcs[fn])
        elif FUNC_ADDR_RE.match(fn):
            addr = int(fn[5:], 16)
            if addr in ov_addrs or addr >= 0x801CE400:
                needed.setdefault(fn, addr)
    return needed


def _partition_overlay_symbols(
    img_id: str,
    ef_all: set[str],
    ev_all: set[str],
    ud_all: set[str],
    func_owners: dict[str, list[str]],
    var_owners: dict[str, list[str]],
    res_defined: set[str],
    res_refs: set[str],
    all_ov_refs: dict[str, set[str]],
    needed_tramps: dict[str, int],
    all_window_syms: set[str],
    sdk: set[str],
) -> tuple[list[str], list[str], list[str], list[str]]:
    unpref_funcs: list[str] = []
    pref_funcs: list[str] = []
    for fn in sorted(ef_all):
        if fn in sdk:
            continue
        ext_ref = fn in res_refs or any(o != img_id for o in all_ov_refs.get(fn, ()))
        is_unpref = fn in ud_all or (
            ext_ref
            and len(func_owners.get(fn, ())) == 1
            and fn not in needed_tramps
            and fn not in res_defined
        )
        (unpref_funcs if is_unpref else pref_funcs).append(fn)

    unpref_vars: list[str] = []
    pref_vars: list[str] = []
    for vr in sorted(ev_all):
        if vr in sdk or vr in res_defined:
            continue
        ext_ref = vr in res_refs or any(o != img_id for o in all_ov_refs.get(vr, ()))
        is_unpref = ext_ref and len(var_owners.get(vr, ())) == 1 and vr not in all_window_syms
        (unpref_vars if is_unpref else pref_vars).append(vr)
    return unpref_funcs, pref_funcs, unpref_vars, pref_vars


def _select_split_units(
    decomp: Path,
    active: list[Unit],
    unit_cache: dict[Path, UnitSymbols],
    sub_parents: AbstractSet[str],
) -> tuple[list[Unit], list[Unit]]:
    split_units = [
        u
        for u in active
        if len(active) > 1
        and (
            Path(u.file).name == "overlay_header.c"
            or (
                Path(u.file).name.startswith("overlay_data")
                and bool(unit_cache[decomp / u.file].all_vars & sub_parents)
            )
        )
    ]
    unity_units = sorted(
        (u for u in active if u not in split_units),
        key=lambda u: (1 if Path(u.file).name.startswith("overlay_data") else 0, u.file),
    )
    return split_units, unity_units


def _collect_include_dirs(decomp: Path, active: list[Unit]) -> list[str]:
    inc_dirs: list[str] = []
    for u in active:
        for inc in (*u.includes, (decomp / u.file).parent.as_posix()):
            p_inc = (decomp / inc).as_posix() if not Path(inc).is_absolute() else inc
            if p_inc not in inc_dirs:
                inc_dirs.append(p_inc)
    return inc_dirs


def _emit_overlay_unity_tu(
    decomp: Path,
    img: Image,
    ov_dir: Path,
    unit_info: tuple[set[str], set[str], set[str], set[str]],
    func_owners: dict[str, list[str]],
    var_owners: dict[str, list[str]],
    res_defined: set[str],
    res_refs: set[str],
    all_ov_refs: dict[str, set[str]],
    needed_tramps: dict[str, int],
    all_window_syms: set[str],
    win_list: list[tuple[str, str]],
    raw_sub_list: list[tuple[str, str, int]],
    sdk: set[str],
    sym_prefix: str,
    unit_cache: dict[Path, UnitSymbols],
) -> tuple[dict[str, Any], str]:
    img_id = img.id
    pref = overlay_prefix(img_id)
    ef_all, ev_all, sf_all, ud_all = unit_info

    local_macros: set[str] = set()
    for u in img.units:
        for h in (decomp / u.file).parent.glob("*.h"):
            local_macros.update(scan_header_macros(h))
    sub_list = [row for row in raw_sub_list if row[0] not in local_macros]
    sub_names = {s for s, _, _ in sub_list}

    unpref_funcs, pref_funcs, unpref_vars, pref_vars = _partition_overlay_symbols(
        img_id,
        ef_all,
        ev_all,
        ud_all,
        func_owners,
        var_owners,
        res_defined,
        res_refs,
        all_ov_refs,
        needed_tramps,
        all_window_syms,
        sdk,
    )

    needed_addrs = set(needed_tramps.values())
    static_slots = {
        fn.name: f"{pref}slot_{fn.name}"
        for fn in img.funcs
        if fn.name in sf_all and fn.addr in needed_addrs
    }

    prefix_hdr = [f"/* Generated by tools/gen.py for {img_id}; never edit. */"]
    prefix_hdr += [f"#define {s} {pref}{s}" for s in sorted(set(pref_funcs) | set(pref_vars))]
    for s in sorted(sub_names):
        prefix_hdr += [f"#ifndef {s}", f"#define {s} {pref}{s}", "#endif"]
    prefix_hdr.append("")

    active = [u for u in img.units if not u.key.startswith(SDK_PREFIX)]
    split_units, unity_units = _select_split_units(
        decomp, active, unit_cache, {parent for _, parent, _ in sub_list} | local_macros
    )
    inc_dirs = _collect_include_dirs(decomp, active)

    tu_lines = [
        *prefix_hdr,
        *(f'#include "{(decomp / u.file).as_posix()}"' for u in unity_units),
    ]
    if static_slots or win_list or sub_list:
        tu_lines.append("")
    for fn, slot_name in sorted(static_slots.items()):
        tu_lines.append(f"const void* const {slot_name} = (const void*)&{fn};")

    split_var_map: dict[str, str] = {}
    split_defined: dict[str, set[str]] = {}
    pref_var_set = set(pref_vars)
    for su in split_units:
        stem = Path(su.file).stem
        su_syms = unit_cache[decomp / su.file]
        su_defs: set[str] = set()
        for v in su_syms.all_vars:
            split_var_map[v] = stem
            su_defs.add(f"{pref}{v}" if v in pref_var_set else v)
        split_defined[stem] = su_defs

    win_meta: list[list[str]] = []
    split_win_lines: dict[str, list[str]] = {}
    for win_sym, local_var in win_list:
        dptr, dsz = f"{pref}dptr_{win_sym}", f"{pref}dsz_{win_sym}"
        pair = [
            f"const void* const {dptr} = (const void*)&{local_var};",
            f"const size_t {dsz} = sizeof({local_var});",
        ]
        if local_var in split_var_map:
            split_win_lines.setdefault(split_var_map[local_var], []).extend(pair)
        else:
            tu_lines.extend(pair)
        win_meta.append([win_sym, dptr, dsz])

    ov_ptr_arrays = frozenset().union(*(unit_cache[decomp / u.file].ptr_arrays for u in active))
    all_alias_specs = [
        AliasSpec(
            sym=f"{pref}{sub_sym}",
            parent=f"{pref}{parent}" if parent in pref_var_set else parent,
            offset=_sub_alias_offset(parent, off, ov_ptr_arrays),
            is_global=True,
            parent_c_name=parent,
        )
        for sub_sym, parent, off in sorted(sub_list)
    ]
    main_specs, split_specs = partition_split_aliases(all_alias_specs, split_var_map)

    main_defined = (
        {f"{pref}{s}" for s in (*pref_funcs, *pref_vars)} | set(unpref_funcs) | set(unpref_vars)
    )
    tu_lines.extend(emit_aliases(main_specs, sym_prefix=sym_prefix, defined_in_tu=main_defined))

    slug = img_id.removeprefix("emi/").replace("/", "_")
    tu_path = ov_dir / f"ov_{slug}.c"
    write_if_changed(tu_path, "\n".join(tu_lines) + "\n")
    tu_files = [tu_path.as_posix()]
    for su in split_units:
        stem = Path(su.file).stem
        su_path = ov_dir / f"ov_{slug}__{stem}.c"
        su_alias_lines = emit_aliases(
            split_specs.get(stem, ()),
            sym_prefix=sym_prefix,
            defined_in_tu=split_defined.get(stem, frozenset()),
        )
        su_lines = [
            *prefix_hdr,
            f'#include "{(decomp / su.file).as_posix()}"',
            *split_win_lines.get(stem, []),
            *su_alias_lines,
        ]
        write_if_changed(su_path, "\n".join(su_lines) + "\n")
        tu_files.append(su_path.as_posix())

    meta: dict[str, Any] = {
        "prefix": pref,
        "funcs": pref_funcs,
        "vars": pref_vars,
        "unprefixed_funcs": unpref_funcs,
        "unprefixed_vars": unpref_vars,
        "static_fn_slots": static_slots,
        "window_bindings": win_meta,
        "sub_aliases": sorted(sub_names),
    }
    return meta, f"ov_{slug}|{img_id}|{';'.join(f'-I{i}' for i in inc_dirs)}|{';'.join(tu_files)}"


def _scan_overlay_images(
    decomp: Path, ov_images: list[Image], unit_cache: dict[Path, UnitSymbols]
) -> tuple[
    dict[str, tuple[set[str], set[str], set[str], set[str]]],
    dict[str, list[str]],
    dict[str, list[str]],
    dict[str, set[str]],
]:
    ov_unit_info: dict[str, tuple[set[str], set[str], set[str], set[str]]] = {}
    func_owners: dict[str, list[str]] = {}
    var_owners: dict[str, list[str]] = {}
    all_ov_refs: dict[str, set[str]] = {}

    for img in ov_images:
        img_id = img.id
        ef_all: set[str] = set()
        ev_all: set[str] = set()
        sf_all: set[str] = set()
        ud_all: set[str] = set()
        refs: set[str] = set()
        seen_dirs: set[Path] = set()
        for u in img.units:
            if u.key.startswith(SDK_PREFIX):
                continue
            p = decomp / u.file
            syms = unit_cache[p]
            ef_all.update(syms.ext_fns)
            ev_all.update(syms.ext_vars)
            sf_all.update(syms.static_fns)
            ud_all.update(syms.undefs)
            refs.update(syms.idents)
            if p.parent not in seen_dirs:
                seen_dirs.add(p.parent)
                for h in p.parent.glob("*.h"):
                    refs.update(scan_identifiers(h.read_text(errors="replace")))
        for fn in img.funcs:
            if fn.name not in sf_all:
                ef_all.add(fn.name)
        ov_unit_info[img_id] = (ef_all, ev_all, sf_all, ud_all)
        for fn_name in ef_all:
            func_owners.setdefault(fn_name, []).append(img_id)
        for vr in ev_all:
            var_owners.setdefault(vr, []).append(img_id)
        for r in refs:
            all_ov_refs.setdefault(r, set()).add(img_id)
    return ov_unit_info, func_owners, var_owners, all_ov_refs


def _emit_resident_groups(
    decomp: Path,
    gen_dir: Path,
    res_units: list[tuple[str, Unit]],
    res_sub_aliases: dict[str, dict[str, list[tuple[str, str, int]]]],
    sym_prefix: str,
    unit_cache: dict[Path, UnitSymbols],
) -> list[str]:
    res_groups: dict[tuple[str, tuple[str, ...]], list[str]] = {}
    sub_dir = gen_dir / "sub_aliases"
    for img_id, u in res_units:
        src_file = decomp / u.file
        src_path = src_file.as_posix()
        aliases = res_sub_aliases.get(img_id, {}).get(src_path, [])
        if aliases:
            syms = unit_cache[src_file]
            specs = [
                AliasSpec(
                    sym=sub_sym,
                    parent=parent,
                    offset=_sub_alias_offset(parent, off, syms.ptr_arrays),
                    parent_c_name=parent,
                )
                for sub_sym, parent, off in sorted(aliases)
            ]
            w_lines = [
                f"/* Generated by tools/gen.py; sub-field aliases for {src_file.name}. */",
                f'#include "{src_path}"',
                *emit_aliases(
                    specs,
                    sym_prefix=sym_prefix,
                    defined_in_tu=syms.ext_defined | syms.static_vars,
                ),
            ]
            w_path = sub_dir / f"res_{src_file.name}"
            write_if_changed(w_path, "\n".join(w_lines) + "\n")
            compile_file = w_path.as_posix()
        else:
            compile_file = src_path

        incs = [(decomp / i).as_posix() for i in u.includes] or [
            (decomp / "src").as_posix(),
            (decomp / "include").as_posix(),
            src_file.parent.as_posix(),
        ]
        res_groups.setdefault((img_id, tuple(f"-I{i}" for i in incs)), []).append(compile_file)

    return [
        f"resident_{res_n}|{img_id}|{';'.join(opts_t)}|{';'.join(files)}"
        for res_n, ((img_id, opts_t), files) in enumerate(sorted(res_groups.items()), start=1)
    ]


def _scan_all_units(
    decomp: Path, manifest: Manifest, res_set: set[str], include_overlays: bool
) -> tuple[
    dict[Path, UnitSymbols],
    set[str],
    set[str],
    list[tuple[str, Unit]],
    list[Image],
]:
    decomp_src = decomp / "src"
    unit_cache: dict[Path, UnitSymbols] = {}
    res_defined: set[str] = set()
    res_refs: set[str] = set()
    res_units: list[tuple[str, Unit]] = []
    ov_images: list[Image] = []

    for img in manifest.images:
        if img.id == "exe/logo":
            continue
        units = [u for u in img.units if not u.key.startswith(SDK_PREFIX)]
        for u in units:
            p = decomp / u.file
            if p not in unit_cache:
                unit_cache[p] = scan_unit_symbols(p, decomp_src)
        if img.id in res_set:
            for u in units:
                p = decomp / u.file
                syms = unit_cache[p]
                res_units.append((img.id, u))
                res_defined.update(syms.ext_defined)
                res_refs.update(syms.idents)
        elif include_overlays and units:
            ov_images.append(img)

    for h_root in (decomp / "include", decomp / "src" / "overlays"):
        if h_root.is_dir():
            for h in h_root.rglob("*.h"):
                res_refs.update(scan_identifiers(h.read_text(errors="replace")))

    return unit_cache, res_defined, res_refs, res_units, ov_images


def cmd_units(args: argparse.Namespace) -> None:
    decomp = args.decomp.resolve()
    manifest = load_manifest(decomp)
    sdk = sdk_names(decomp, manifest)
    res_set = set(args.image)
    sym_prefix: str = args.sym_prefix

    window_bindings = _collect_window_bindings(decomp, manifest)
    all_window_syms = {w for lst in window_bindings.values() for w, _ in lst}

    unit_cache, res_defined, res_refs, res_units, ov_images = _scan_all_units(
        decomp, manifest, res_set, bool(args.overlays)
    )
    ov_unit_info, func_owners, var_owners, all_ov_refs = _scan_overlay_images(
        decomp, ov_images, unit_cache
    )

    ext_called_ov = {fn for fn in (res_refs | set(all_ov_refs)) if FUNC_ADDR_RE.match(fn)}
    for img in ov_images:
        for fn in img.funcs:
            if fn.name in res_refs or any(o != img.id for o in all_ov_refs.get(fn.name, ())):
                ext_called_ov.add(fn.name)
    needed_tramps = _needed_trampoline_map(manifest, res_set, sdk, ext_called_ov)

    ov_sub_aliases, res_sub_aliases = _collect_sub_aliases(
        decomp, manifest, res_set, all_window_syms, res_refs | set(all_ov_refs), sdk, unit_cache
    )

    ov_meta: dict[str, dict[str, Any]] = {}
    lines: list[str] = []
    for img in ov_images:
        meta, line = _emit_overlay_unity_tu(
            decomp,
            img,
            args.gen / "overlays",
            ov_unit_info[img.id],
            func_owners,
            var_owners,
            res_defined,
            res_refs,
            all_ov_refs,
            needed_tramps,
            all_window_syms,
            window_bindings.get(img.id, []),
            ov_sub_aliases.get(img.id, []),
            sdk,
            sym_prefix,
            unit_cache,
        )
        ov_meta[img.id] = meta
        lines.append(line)

    lines.extend(
        _emit_resident_groups(decomp, args.gen, res_units, res_sub_aliases, sym_prefix, unit_cache)
    )

    lines.append(f"DEP|{decomp / 'exports' / 'port_manifest.json'}")
    res_sub_syms = sorted(
        {s for by_file in res_sub_aliases.values() for lst in by_file.values() for s, _, _ in lst}
    )
    write_if_changed(
        args.gen / "ov_meta.json",
        json.dumps(
            {"overlays": ov_meta, "trampolines": needed_tramps, "res_sub_syms": res_sub_syms},
            sort_keys=True,
        )
        + "\n",
    )
    write_if_changed(args.gen / "units.txt", "\n".join(lines) + "\n")
    write_if_changed(args.gen / "probe.json", json.dumps({"decomp": decomp.as_posix()}))
    sys.stdout.write("\n".join(lines) + "\n")


# =============================================================================
# Native BSS, Trampolines & Dispatch Tables (`image native`)
# =============================================================================


def _decl_from_layout(name: str, info: GrownLayout) -> str:
    t = info.type
    if "[" in t:
        base, dims = t.split("[", 1)
        return f"{base.strip()} {name}[{dims};"
    return f"{t} {name};"


def _resolve_grown_subfield(
    addr: int, layouts: dict[str, GrownLayout]
) -> tuple[str, int | str] | None:
    for cname, info in layouts.items():
        if not (info.addr <= addr < info.addr + info.size):
            continue
        off = addr - info.addr
        if off == 0 or info.kind == "bytes":
            return cname, off
        base_type = info.type.split("[", 1)[0].strip()

        parts: list[str] = []
        rem = off
        if info.elem_size > 0 and info.dims:
            idx, rem = divmod(rem, info.elem_size)
            if idx:
                sz_expr = "sizeof(void*)" if info.kind == "ptr_array" else f"sizeof({base_type})"
                parts.append(f"{idx} * {sz_expr}")
        if rem > 0 and info.fields:
            best_f = max(((fo, fn) for fo, fn in info.fields if fo <= rem), default=None)
            if best_f is not None:
                parts.append(f"offsetof({base_type}, {best_f[1]})")
                rem -= best_f[0]
        if rem:
            parts.append(f"0x{rem:X}")
        return cname, " + ".join(parts) if parts else 0
    return None


def _resolve_bss_target(
    addr: int,
    layouts: dict[str, GrownLayout],
    scratchpad_layout: GrownLayout | None = None,
) -> tuple[str, int | str] | None:
    if 0x1F800000 <= addr < 0x1F800400:
        if scratchpad_layout is not None and addr >= 0x1F800010:
            hit = _resolve_grown_subfield(addr, {"bof3_psx_scratchpad": scratchpad_layout})
            if hit is not None:
                return hit
        return "bof3_psx_scratchpad", addr - 0x1F800000
    if 0x80010000 <= addr < 0x80140000:
        return "bof3_psx_arenas", addr - 0x80010000
    hit = _resolve_grown_subfield(addr, layouts)
    if hit is not None:
        return hit
    for start, end, slab, _ in BSS_SLABS:
        if start <= addr < end:
            return slab, addr - start
    return None


def _collect_bss_aliases(
    decomp: Path,
    manifest: Manifest,
    bss_layouts: dict[str, GrownLayout],
    sp_layout: GrownLayout | None,
    seen_syms: set[str],
) -> list[AliasSpec]:
    entries: list[AliasSpec] = [AliasSpec("g_ScratchPad", "bof3_psx_scratchpad", 0)]
    seen_syms.add("g_ScratchPad")

    def try_add(sym: str, addr: int) -> None:
        if sym in seen_syms:
            return
        target = _resolve_bss_target(addr, bss_layouts, sp_layout)
        if target is not None:
            entries.append(AliasSpec(sym, target[0], target[1]))
            seen_syms.add(sym)

    for alias in manifest.aliases:
        try_add(alias.symbol, alias.addr)
    for addr_raw, sym in sorted(manifest.addr_data_symbols):
        try_add(sym, addr_raw)
    for img in manifest.images:
        if img.id == "exe/logo":
            continue
        for entry in img.data:
            try_add(entry.name, entry.addr)
    for base in (decomp / "include", decomp / "src"):
        if not base.is_dir():
            continue
        for f in base.rglob("*.[ch]"):
            for sym, addr in scan_spelled_data_syms(f.read_text(errors="replace")):
                try_add(sym, addr)
    return entries


RESIDENT_STRUCT_POINTERS: dict[str, tuple[tuple[str, str | None, str | None], ...]] = {
    "AreaCellPacketList": (("offsetof(AreaCellPacketList, tail)", None, None),),
    "Thread": (
        ("offsetof(Thread, entry)", None, None),
        ("offsetof(Thread, work)", None, None),
    ),
    "ScrollActor": (
        ("offsetof(ScrollActor, base.sprite_section)", None, None),
        ("offsetof(ScrollActor, base.script)", None, None),
        ("offsetof(ScrollActor, base.range_54)", None, None),
    ),
    "SpawnedActor": (
        ("offsetof(SpawnedActor, sprite_section)", None, None),
        ("offsetof(SpawnedActor, script)", None, None),
        ("offsetof(SpawnedActor, range_54)", None, None),
    ),
    "PaletteFade": (("offsetof(PaletteFade, target)", None, None),),
    "GraphicsPaletteAnimation": (
        ("offsetof(GraphicsPaletteAnimation, source_table)", None, None),
        ("offsetof(GraphicsPaletteAnimation, current_entry)", None, None),
        ("offsetof(GraphicsPaletteAnimation, owner)", None, None),
    ),
    "GameState": (
        ("offsetof(GameState, members[0].linked)", "sizeof(PartyMember)", "3U"),
        ("offsetof(GameState, members[0].script)", "sizeof(PartyMember)", "3U"),
        ("offsetof(GameState, members[0].range_54)", "sizeof(PartyMember)", "3U"),
        ("offsetof(GameState, current)", "0U", "1U"),
    ),
    "BattleState": (
        ("offsetof(BattleState, active_actor)", None, None),
        ("offsetof(BattleState, action)", None, None),
        ("offsetof(BattleState, selected_actor)", None, None),
        ("offsetof(BattleState, active_turn)", None, None),
        ("offsetof(BattleState, actor_self)", None, None),
        ("offsetof(BattleState, target_record)", None, None),
        ("offsetof(BattleState, choose_ending_hook)", None, None),
        ("offsetof(BattleState, end_hook)", None, None),
        ("offsetof(BattleState, boss_event_hook)", None, None),
    ),
    "Actor": (
        ("offsetof(Actor, sprite_section)", None, None),
        ("offsetof(Actor, script)", None, None),
        ("offsetof(Actor, range_54)", None, None),
    ),
    "PanelSortItem": (
        ("offsetof(PanelSortItem, primitive)", None, None),
        ("offsetof(PanelSortItem, work)", None, None),
    ),
    "MenuPanelTask": (("offsetof(MenuPanelTask, item_table)", None, None),),
    "MessageState": (
        ("offsetof(MessageState, entry)", None, None),
        ("offsetof(MessageState, cursor)", None, None),
        ("offsetof(MessageState, return_cursor)", None, None),
    ),
    "AreaMap": (("offsetof(AreaMap, cell_codes)", None, None),),
}

RESIDENT_SLAB_POINTERS: tuple[tuple[str, int], ...] = (
    ("bof3_slus_bss_1", 0x6844),
    ("bof3_slus_bss_2", 0x8018E7D4 - 0x80183B78),
    ("bof3_slus_bss_2", 0x8018E988 - 0x80183B78),
)


def _resident_pointer_span_entries(
    region_index: dict[str, int],
    grown_region_names: list[str],
    bss_layouts: dict[str, GrownLayout],
) -> list[str]:
    entries: list[str] = []
    for slab, off in RESIDENT_SLAB_POINTERS:
        if slab in region_index:
            entries.append(f"    {{{region_index[slab]}U, 0x{off:X}U, 0U, 1U}},")
    for cname in grown_region_names:
        idx = region_index[cname]
        info = bss_layouts[cname]
        if info.kind == "ptr":
            entries.append(f"    {{{idx}U, 0U, 0U, 1U}},")
        elif info.kind == "ptr_array":
            entries.append(
                f"    {{{idx}U, 0U, (uint32_t)sizeof(void*), "
                f"(uint32_t)(sizeof({cname}) / sizeof(void*))}},"
            )
        elif "SS_SEQ_TABSIZ" in info.type:
            for slot in range(4):
                entries.append(
                    f"    {{{idx}U, (uint32_t)({slot}U * sizeof(void*)), "
                    f"(uint32_t)SS_SEQ_TABSIZ, (uint32_t)(sizeof({cname}) / SS_SEQ_TABSIZ)}},"
                )
        else:
            base_type = info.type.split("[", 1)[0].strip()
            for off_expr, stride_ov, count_ov in RESIDENT_STRUCT_POINTERS.get(base_type, ()):
                stride = stride_ov or (
                    f"(uint32_t)sizeof({base_type})" if info.kind == "struct_array" else "0U"
                )
                count = count_ov or (
                    f"(uint32_t)(sizeof({cname}) / sizeof({base_type}))"
                    if info.kind == "struct_array"
                    else "1U"
                )
                entries.append(f"    {{{idx}U, (uint32_t){off_expr}, {stride}, {count}}},")
    return entries


def _emit_resident_bss_c(
    out_path: Path,
    decomp: Path,
    manifest: Manifest,
    ov_meta: dict[str, dict[str, Any]],
    res_defined: set[str],
    window_syms: list[str],
    tramp_names: set[str],
    extra_skip: set[str],
    sym_prefix: str,
) -> None:
    layouts = manifest.grown_struct_layouts
    ov_defined = {
        s
        for info in ov_meta.values()
        for s in (*info.get("unprefixed_vars", []), *info.get("unprefixed_funcs", []))
    }
    bss_layouts = {
        k: v
        for k, v in layouts.items()
        if k not in res_defined
        and k not in ov_defined
        and k != "g_ScratchPad"
        and v.addr != 0x1F800000
    }
    seen_syms = (
        set(res_defined)
        | set(bss_layouts)
        | set(window_syms)
        | set(tramp_names)
        | ov_defined
        | extra_skip
        | {"g_AreaCellPrims", "D_80150000", "D_8016432C"}
    )
    alias_specs = _collect_bss_aliases(
        decomp, manifest, bss_layouts, layouts.get("g_ScratchPad"), seen_syms
    )

    lines = [
        "/* Generated by tools/gen.py; never edit. Native 64-bit resident BSS definitions. */",
        "#include <stddef.h>",
        "#include <stdint.h>",
        "#include <string.h>",
        '#include "common.h"',
        '#include "area/area.h"',
        '#include "area/map.h"',
        '#include "engine/area/map/map.h"',
        '#include "battle/records.h"',
        '#include "overlays/battle/battle.h"',
        '#include "game/game.h"',
        '#include "game/state.h"',
        '#include "menu/gameui.h"',
        '#include "menu/panel.h"',
        '#include "menu/save.h"',
        '#include "slus/exports.h"',
        '#include "sys/actor.h"',
        '#include "sys/cd.h"',
        '#include "sys/sched.h"',
        '#include "sys/scratchpad.h"',
        "",
        "#ifdef __APPLE__",
        '#define BOF3_BSS_SLAB_ATTR __attribute__((section("__DATA,__data"), aligned(16)))',
        "#else",
        "#define BOF3_BSS_SLAB_ATTR __attribute__((aligned(16)))",
        "#endif",
        "",
        "DECOMP_STATIC_ASSERT(pod_SaveData, sizeof(SaveData) == 0x10B0);",
        "DECOMP_STATIC_ASSERT(pod_GfxFrame, sizeof(GfxFrame) >= 0x90);",
        "DECOMP_STATIC_ASSERT(pod_EMIStream, sizeof(EMIStream) == 0x32C);",
        "DECOMP_STATIC_ASSERT(pod_POLY_FT4, sizeof(POLY_FT4) >= 0x28);",
        "",
        "uint8_t D_80150000;",
        "uint8_t D_8016432C;",
        "",
        "uint8_t bof3_psx_arenas[0x130000] BOF3_BSS_SLAB_ATTR = {0};",
        "uint8_t bof3_psx_scratchpad[0x410] BOF3_BSS_SLAB_ATTR = {0};",
        "POLY_FT4 g_AreaCellPrims[1024][2] BOF3_BSS_SLAB_ATTR = {0};",
        "",
        *(f"uint8_t {slab}[0x{sz:X}] BOF3_BSS_SLAB_ATTR = {{0}};" for _, _, slab, sz in BSS_SLABS),
        "",
    ]

    grown_region_names: list[str] = []
    for cname, info in sorted(bss_layouts.items(), key=lambda kv: kv[1].addr):
        init = "0" if info.kind == "ptr" else "{0}"
        lines.append(f"{_decl_from_layout(cname, info).rstrip(';')} BOF3_BSS_SLAB_ATTR = {init};")
        grown_region_names.append(cname)

    if window_syms:
        lines += ["", *(f"extern uint8_t {w}[0x{WINDOW_SLOT_BYTES:X}];" for w in window_syms)]

    region_order = (
        [slab for _, _, slab, _ in BSS_SLABS]
        + ["g_AreaCellPrims"]
        + grown_region_names
        + list(window_syms)
    )
    region_index = {name: i for i, name in enumerate(region_order)}
    pointer_span_entries = _resident_pointer_span_entries(
        region_index, grown_region_names, bss_layouts
    )

    lines += [
        "",
        "typedef struct Bof3StateRegion {",
        "    void* ptr;",
        "    size_t size;",
        "    void* const* ptr_slot;",
        "    const size_t* size_slot;",
        "} Bof3StateRegion;",
        "",
        "typedef struct Bof3StatePointerSpan {",
        "    uint32_t region_index;",
        "    uint32_t base_offset;",
        "    uint32_t stride;",
        "    uint32_t count;",
        "} Bof3StatePointerSpan;",
        "",
        "const Bof3StateRegion bof3_resident_bss_regions[] = {",
        *(f"    {{{slab}, sizeof({slab}), NULL, NULL}}," for _, _, slab, _ in BSS_SLABS),
        "    {g_AreaCellPrims, sizeof(g_AreaCellPrims), NULL, NULL},",
        *(f"    {{&{cname}, sizeof({cname}), NULL, NULL}}," for cname in grown_region_names),
        *(f"    {{{w}, sizeof({w}), NULL, NULL}}," for w in window_syms),
        "};",
        "",
        "const size_t bof3_resident_bss_region_count =",
        "    sizeof(bof3_resident_bss_regions) / sizeof(bof3_resident_bss_regions[0]);",
        "",
        "const Bof3StatePointerSpan bof3_resident_pointer_spans[] = {",
        *pointer_span_entries,
        "};",
        "",
        "const size_t bof3_resident_pointer_span_count =",
        "    sizeof(bof3_resident_pointer_spans) / sizeof(bof3_resident_pointer_spans[0]);",
        "",
        "void bof3_zero_resident_bss(void) {",
        "    size_t i;",
        "    for (i = 0; i < bof3_resident_bss_region_count; ++i) {",
        "        memset(bof3_resident_bss_regions[i].ptr, 0, bof3_resident_bss_regions[i].size);",
        "    }",
        "}",
        "",
        "void bof3_fixup_overlay_entries(void) {}",
        "",
    ]

    lines.extend(emit_aliases(alias_specs, sym_prefix=sym_prefix, emit_anchors=True))
    lines.append("")
    write_if_changed(out_path, "\n".join(lines))


def _norm_type(t: str) -> str:
    t = " ".join(t.replace("volatile", "").replace("register", "").split())
    if "*" in t:
        return "void*"
    words = [w for w in t.replace("const", "").split() if w]
    if not words or words == ["void"]:
        return "void"
    return " ".join(words) if all(w in KNOWN_TYPES for w in words) else "s32"


def _emit_trampoline(
    name: str, addr: int, slot_idx: int, proto: tuple[str, str] | None
) -> list[str]:
    ret, raw_params = (
        ("void", "void") if proto is None else (_norm_type(proto[0]), proto[1].strip())
    )
    if not raw_params or raw_params == "void" or "..." in raw_params:
        p_decl, p_types, p_args = "void", "void", ""
    else:
        decls, types, args = [], [], []
        for i, part in enumerate(raw_params.split(",")):
            pt = part.strip()
            if "(" in pt:
                nt = "void*"
            else:
                tokens = pt.split()
                if (
                    len(tokens) >= 2
                    and not tokens[-1].endswith("*")
                    and tokens[-1] not in KNOWN_TYPES
                ):
                    pt = " ".join(tokens[:-1])
                nt = _norm_type(pt)
            decls.append(f"{nt} a{i}")
            types.append(nt)
            args.append(f"a{i}")
        p_decl, p_types, p_args = ", ".join(decls), ", ".join(types), ", ".join(args)

    call = f"((Fn)target)({p_args});"
    ret_stmt = f"return {call}" if ret != "void" else call
    return [
        f"{ret} {name}({p_decl}) {{",
        f"    typedef {ret} (*Fn)({p_types});",
        f"    const void* target = g_OverlaySlots[{slot_idx}];",
        f'    if (target == (const void*)0) {{ bof3_unbound_call(0x{addr:08X}u, "{name}"); }}',
        f"    {ret_stmt}",
        "}",
    ]


def _resolve_func_dispatch(
    fn_name: str,
    is_res: bool,
    res_defined: set[str],
    pref: str,
    pref_f: set[str],
    unpref_f: set[str],
    static_slots: dict[str, str],
    ext_funcs: set[str],
    ext_slots: set[str],
) -> tuple[str, str]:
    if is_res and fn_name in res_defined:
        ext_funcs.add(fn_name)
        return f"reinterpret_cast<const void*>(&{fn_name})", "nullptr"
    if not is_res and fn_name in static_slots:
        ext_slots.add(static_slots[fn_name])
        return "nullptr", f"&{static_slots[fn_name]}"
    if not is_res and fn_name in unpref_f:
        ext_funcs.add(fn_name)
        return f"reinterpret_cast<const void*>(&{fn_name})", "nullptr"
    if not is_res and fn_name in pref_f:
        cname = f"{pref}{fn_name}"
        ext_funcs.add(cname)
        return f"reinterpret_cast<const void*>(&{cname})", "nullptr"
    return "nullptr", "nullptr"


def _emit_overlays_inl_and_cpp(
    gen_dir: Path,
    manifest: Manifest,
    res_set: set[str],
    res_defined: set[str],
    ov_meta: dict[str, dict[str, Any]],
    addr_to_slot: dict[int, int],
    window_syms: list[str],
) -> None:
    ext_funcs: set[str] = set()
    ext_slots: set[str] = set()
    ext_dsz: set[str] = set()
    inl_arrays: list[str] = []
    inl_images: list[str] = []

    for img_idx, img in enumerate(manifest.images):
        if img.id == "exe/logo":
            continue
        is_res = img.id in res_set
        info = ov_meta.get(img.id, {})
        pref = str(info.get("prefix", ""))
        pref_f = set(info.get("funcs", []))
        unpref_f = set(info.get("unprefixed_funcs", []))
        static_slots: dict[str, str] = info.get("static_fn_slots", {})

        fn_rows: list[str] = []
        for fn in img.funcs:
            slot_expr = (
                f"&g_OverlaySlots[{addr_to_slot[fn.addr]}]"
                if (not is_res and fn.addr in addr_to_slot)
                else "nullptr"
            )
            native_expr, nslot_expr = _resolve_func_dispatch(
                fn.name,
                is_res,
                res_defined,
                pref,
                pref_f,
                unpref_f,
                static_slots,
                ext_funcs,
                ext_slots,
            )
            fn_rows.append(
                f'    {{0x{fn.addr:08X}U, 0x{fn.size:X}U, "{fn.name}", '
                f"{native_expr}, {nslot_expr}, {slot_expr}}},"
            )

        bind_rows: list[str] = []
        for w_sym, dptr, dsz in info.get("window_bindings", []):
            ext_slots.add(dptr)
            ext_dsz.add(dsz)
            bind_rows.append(f"    {{{w_sym}, nullptr, 0U, &{dptr}, &{dsz}}},")

        if fn_rows:
            inl_arrays += [f"const engine::ImageFunction kFuncs_{img_idx}[] = {{", *fn_rows, "};"]
        if bind_rows:
            inl_arrays += [
                f"const engine::OverlayDataBinding kBinds_{img_idx}[] = {{",
                *bind_rows,
                "};",
            ]

        f_span = f"kFuncs_{img_idx}" if fn_rows else "{}"
        b_span = f"kBinds_{img_idx}" if bind_rows else "{}"
        inl_images.append(
            f'    {{"{img.id}", "{img.disc_id}", {f_span}, {b_span}, {{}}, '
            f"0x{img.load:08X}U, 0x{img.module_id:08X}U, "
            f"0x{img.code[0]:08X}U, 0x{img.code[1]:08X}U}},"
        )

    slot_count = max(len(addr_to_slot), 1)
    inl_lines = [
        "/* Generated by tools/gen.py; never edit. Flat overlay dispatch table. */",
        'extern "C" {',
        f"extern const void* g_OverlaySlots[{slot_count}];",
        *(f"void {fn}(void);" for fn in sorted(ext_funcs)),
        *(f"extern const void* const {s};" for s in sorted(ext_slots)),
        *(f"extern const std::size_t {s};" for s in sorted(ext_dsz)),
        *(f"extern std::uint8_t {w}[0x{WINDOW_SLOT_BYTES:X}];" for w in sorted(window_syms)),
        "}",
        "",
        "namespace {",
        *inl_arrays,
        "const engine::ProgramImage kProgramImages[] = {",
        *inl_images,
        "};",
        "}",
    ]
    write_if_changed(gen_dir / "overlays.inl", "\n".join(inl_lines) + "\n")

    cpp_lines = [
        "/* Generated by tools/gen.py; never edit. */",
        '#include "machine/images.h"',
        "#include <cstddef>",
        "#include <cstdint>",
        "#include <span>",
        '#include "overlays.inl"',
        "",
        "namespace bof3::generated {",
        "extern const std::span<const engine::ProgramImage> kProgramImages = ::kProgramImages;",
        "} // namespace bof3::generated",
        "",
    ]
    write_if_changed(gen_dir / "program_images.cpp", "\n".join(cpp_lines))


def cmd_native(args: argparse.Namespace) -> None:
    decomp = args.decomp.resolve()
    decomp_src = decomp / "src"
    manifest = load_manifest(decomp)
    sdk = sdk_names(decomp, manifest)
    res_set = set(args.image)
    meta_blob: dict[str, Any] = json.loads((args.gen / "ov_meta.json").read_text())
    ov_meta: dict[str, dict[str, Any]] = meta_blob["overlays"]
    needed_tramps = {k: int(v) for k, v in meta_blob["trampolines"].items()}

    res_defined: set[str] = set()
    for img in manifest.images:
        if img.id in res_set:
            for u in img.units:
                if not u.key.startswith(SDK_PREFIX):
                    syms = scan_unit_symbols(decomp / u.file, decomp_src)
                    res_defined.update(syms.ext_defined)

    window_syms = sorted(
        {row[0] for info in ov_meta.values() for row in info.get("window_bindings", [])}
    )
    unpref_ov_syms = {
        s
        for info in ov_meta.values()
        for s in (*info.get("unprefixed_funcs", []), *info.get("unprefixed_vars", []))
    }
    tramp_syms = {
        fn: addr
        for fn, addr in needed_tramps.items()
        if fn not in res_defined and fn not in unpref_ov_syms
    }

    _emit_resident_bss_c(
        args.gen / "resident_bss.c",
        decomp,
        manifest,
        ov_meta,
        res_defined,
        window_syms,
        set(tramp_syms),
        sdk | set(meta_blob.get("res_sub_syms", [])),
        args.sym_prefix,
    )

    win_lines = [
        "/* Generated by tools/gen.py; never edit. Overlay data windows. */",
        "#include <stdint.h>",
        "",
        *(
            f"uint8_t {w}[0x{WINDOW_SLOT_BYTES:X}] __attribute__((aligned(16)));"
            for w in window_syms
        ),
    ]
    write_if_changed(args.gen / "overlay_windows.c", "\n".join(win_lines) + "\n")

    slot_addrs = sorted(set(tramp_syms.values()))
    addr_to_slot = {addr: idx for idx, addr in enumerate(slot_addrs)}
    protos = collect_prototypes(decomp)
    tramp_lines = [
        "/* Generated by tools/gen.py; never edit. Flat overlay dispatch table & trampolines. */",
        '#include "common.h"',
        "",
        f"const void* g_OverlaySlots[{max(len(slot_addrs), 1)}] = {{0}};",
        "",
    ]
    for fn, addr in sorted(tramp_syms.items()):
        tramp_lines.extend(_emit_trampoline(fn, addr, addr_to_slot[addr], protos.get(fn)))
    write_if_changed(args.gen / "overlay_trampolines.c", "\n".join(tramp_lines) + "\n")

    _emit_overlays_inl_and_cpp(
        args.gen, manifest, res_set, res_defined, ov_meta, addr_to_slot, window_syms
    )


# =============================================================================
# Auxiliary CLI Subcommands & Entrypoint
# =============================================================================


def _read_defined_symbols(binary: Path, sym_prefix: str, nm_bin: str | None) -> set[str]:
    nm = nm_bin or shutil.which("nm")
    if not nm:
        sys.exit("nm executable not found")
    proc = subprocess.run([nm, "-g", str(binary)], capture_output=True, text=True, check=False)
    if proc.returncode != 0:
        sys.exit(f"{nm} -g {binary} failed: {proc.stderr.strip()}")
    defined: set[str] = set()
    for line in proc.stdout.splitlines():
        parts = line.split()
        if len(parts) < 2 or parts[-2] == "U":
            continue
        name = parts[-1]
        if sym_prefix and name.startswith(sym_prefix):
            name = name[len(sym_prefix) :]
        defined.add(name)
    return defined


def cmd_check_symbols(args: argparse.Namespace) -> int:
    decomp = args.decomp.resolve()
    manifest = load_manifest(decomp)
    ov_meta: dict[str, dict[str, Any]] = json.loads((args.gen / "ov_meta.json").read_text())[
        "overlays"
    ]
    sdk = sdk_names(decomp, manifest)
    defined = _read_defined_symbols(args.binary, args.sym_prefix, args.nm)

    errors: list[str] = []
    checked = 0
    for img in manifest.images:
        if img.id in RESIDENT_DEFAULT or img.id not in ov_meta:
            continue
        info = ov_meta[img.id]
        pref = str(info["prefix"])
        pref_f = set(info.get("funcs", []))
        unpref_f = set(info.get("unprefixed_funcs", []))
        slots: dict[str, str] = info.get("static_fn_slots", {})
        for fn in img.funcs:
            if fn.name in sdk:
                continue
            exp = slots.get(fn.name) or (
                fn.name if fn.name in unpref_f else (pref + fn.name if fn.name in pref_f else None)
            )
            if exp is not None:
                checked += 1
                if exp not in defined:
                    errors.append(f"missing linked symbol {exp} for {img.id}:{fn.name}")
    if errors:
        for e in errors[:25]:
            sys.stderr.write(f"symbol_check: {e}\n")
        return 1
    print(f"symbol_check: {len(ov_meta)} overlays, {checked} linked symbols verified")
    return 0


def cmd_lint(args: argparse.Namespace) -> int:
    build = args.build.resolve()
    commands: list[dict[str, Any]] = json.loads((build / "compile_commands.json").read_text())
    roots = tuple(str(ROOT / folder) + "/" for folder in ("src", "tests"))
    sources = sorted(
        {
            str((Path(e["directory"]) / e["file"]).resolve())
            for e in commands
            if str((Path(e["directory"]) / e["file"]).resolve()).startswith(roots)
            and not e["file"].endswith(".c")
        }
    )

    def tidy(source: str) -> tuple[int, str]:
        res = subprocess.run(
            [*CLANG_TIDY, "-p", str(build), "--extra-arg=-Wno-ignored-gch", "--quiet", source],
            capture_output=True,
            text=True,
        )
        return res.returncode, res.stdout

    with ThreadPoolExecutor(args.jobs) as pool:
        results = list(pool.map(tidy, sources))
    failed = [out for rc, out in results if rc != 0]
    for out in failed:
        sys.stdout.write(out)
    print(f"lint: {len(sources)} files, {len(failed)} with findings")
    return 1 if failed else 0


def cmd_compare(args: argparse.Namespace) -> int:
    def load_ppm(path: str) -> bytes:
        data = Path(path).read_bytes()
        hdr = b"P6\n1024 512\n255\n"
        if not data.startswith(hdr):
            sys.exit(f"{path}: not a 1024x512 VRAM dump")
        return data[len(hdr) :]

    a, b = load_ppm(args.a), load_ppm(args.b)
    x0, y0, w, h = map(int, args.rect.split(","))
    same = 0
    for y in range(y0, y0 + h):
        row = (y * 1024 + x0) * 3
        for i in range(row, row + w * 3, 3):
            if (
                (a[i] >> 3) == (b[i] >> 3)
                and (a[i + 1] >> 3) == (b[i + 1] >> 3)
                and (a[i + 2] >> 3) == (b[i + 2] >> 3)
            ):
                same += 1
    share = same / (w * h)
    print(f"{share:.4f} of {w}x{h} at ({x0},{y0}) match")
    return 0 if share >= args.min else 1


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(prog="gen.py")
    sub = ap.add_subparsers(dest="command", required=True)

    p_img = sub.add_parser("image")
    img_sub = p_img.add_subparsers(dest="subcmd", required=True)
    for name in ("units", "native"):
        p = img_sub.add_parser(name)
        p.add_argument("--decomp", type=Path, required=True)
        p.add_argument("--image", action="append", required=True)
        p.add_argument("--gen", type=Path, required=True)
        p.add_argument("--sym-prefix", default="")
        if name == "units":
            p.add_argument("--overlays", action="store_true")

    p_cs = sub.add_parser("check-symbols")
    p_cs.add_argument("--decomp", type=Path, required=True)
    p_cs.add_argument("--gen", type=Path, required=True)
    p_cs.add_argument("--binary", type=Path, required=True)
    p_cs.add_argument("--sym-prefix", default="")
    p_cs.add_argument("--nm", default=None)

    p_lint = sub.add_parser("lint")
    p_lint.add_argument("--build", type=Path, default=Path("build/linux-x64"))
    p_lint.add_argument("--jobs", type=int, default=None)

    p_cmp = sub.add_parser("compare")
    p_cmp.add_argument("a")
    p_cmp.add_argument("b")
    p_cmp.add_argument("--rect", default="0,0,1024,512")
    p_cmp.add_argument("--min", type=float, default=0.0)

    args = ap.parse_args(argv)
    if args.command == "image":
        (cmd_units if args.subcmd == "units" else cmd_native)(args)
        return 0
    if args.command == "check-symbols":
        return cmd_check_symbols(args)
    if args.command == "lint":
        return cmd_lint(args)
    return cmd_compare(args)


if __name__ == "__main__":
    sys.exit(main())
