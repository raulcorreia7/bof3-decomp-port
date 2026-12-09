#!/usr/bin/env python3
"""Data-only Zelda64Recomp-style code & table generator for bof3-decomp-port."""

from __future__ import annotations

import argparse
import json
import re
import shutil
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SCHEMA_V1 = "bof3.port-manifest/v1"
RESIDENT_DEFAULT = frozenset({"exe/slus_004_22", "emi/etc/game/00"})
SDK_PREFIX = "src/engine/sdk/"
WINDOW_SLOT_BYTES = 0x400
CLANG_TIDY = ["uvx", "--quiet", "clang-tidy@20.1.0"]

BSS_SLABS = (
    (0x80140000, 0x80149C00, "bof3_slus_bss_1", 0x9C00),
    (0x80183B78, 0x80195800, "bof3_slus_bss_2", 0x11C88),
    (0x80195800, 0x801CE400, "bof3_game_bss", 0x38C00),
    (0x801CE400, 0x801FF000, "bof3_overlay_bss", 0x30C00),
)
EXTRA_GROWN_BSS = (
    (0x80145990, 64, "g_GfxLayerLinks", "OT_TYPE g_GfxLayerLinks[2][GFX_LAYER_COUNT];"),
)
KNOWN_WINDOW_BINDINGS: dict[str, list[tuple[str, str]]] = {
    "emi/world00/area024/14": [("D_801F5ABC", "g_AreaLoad")],
    "emi/world00/area028/13": [("D_801F3DBC", "g_AreaLoad")],
    "emi/scenario/scena16/00": [
        ("D_801F8570", "g_Scenario16RunHandlers"),
        ("D_801F8574", "g_Scenario16DispatchHandlers"),
    ],
}

IDENT_RE = re.compile(r"\b[A-Za-z_][A-Za-z0-9_]*\b")
PROTO_RE = re.compile(r"\b([A-Za-z_]\w*)\s*\(")
FUNC_ADDR_RE = re.compile(r"^func_([0-9A-Fa-f]{8})$")
DATA_ADDR_RE = re.compile(r"^D_([0-9A-Fa-f]{8})$")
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
EXT_FN_RE = re.compile(
    r"(?m)^(?:MATCH\s+|NON_MATCHING\s+)?(?!static\b|typedef\b|extern\b|return\b|if\b|for\b|while\b|switch\b)"
    r"[A-Za-z_][A-Za-z0-9_\s\*]*?\b([A-Za-z_]\w*)\s*\([^;{}]*\)\s*\{"
)
C_PROTO_RE = re.compile(
    r"(?m)^(?:extern\s+)?([A-Za-z_][A-Za-z0-9_\s\*]*?)\s*\b([A-Za-z_]\w*)\s*\(([^;{}]*)\)\s*;"
)
SPELLED_EXTRA_RE = re.compile(r"\b((?:SCENA16_)?D_([0-9A-Fa-f]{8})(?:_[A-Za-z0-9]+)?)\b")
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


def write_if_changed(path: Path, text: str) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    if not path.is_file() or path.read_text() != text:
        path.write_text(text)


def strip_comments(text: str) -> str:
    return COMMENT_RE.sub("", text)


def overlay_prefix(img_id: str) -> str:
    slug = img_id.removeprefix("emi/").replace("/", "_")
    return f"ov_{slug}__"


def load_manifest(decomp: Path) -> dict:
    path = decomp.resolve() / "exports" / "port_manifest.json"
    if not path.is_file():
        sys.exit(f"missing {path}; run decomp manifest export first")
    data = json.loads(path.read_text())
    if data.get("schema") != SCHEMA_V1:
        sys.exit(f"{path}: expected schema {SCHEMA_V1!r}, got {data.get('schema')!r}")
    return data


def sdk_names(decomp: Path, manifest: dict) -> set[str]:
    names = set(manifest.get("sdk_names", []))
    for psyq_dir in (ROOT / "src" / "psx" / "psyq", decomp / "include" / "psyq"):
        if psyq_dir.is_dir():
            for h in psyq_dir.rglob("*.h"):
                names.update(PROTO_RE.findall(h.read_text(errors="replace")))
    return names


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


def _scan_area_id_constants(decomp: Path) -> dict[str, int]:
    out: dict[str, int] = {}
    for h in (decomp / "include").rglob("*.h"):
        txt = h.read_text(errors="replace")
        for name, val in re.findall(r"\b(AREA_ID_\w+)\s*=\s*(0x[0-9A-Fa-f]+|\d+)", txt):
            out[name] = int(val, 0)
        for name, val in re.findall(r"#define\s+(AREA_ID_\w+)\s+(0x[0-9A-Fa-f]+|\d+)", txt):
            out[name] = int(val, 0)
    return out


def _find_area_var(decomp: Path, img: dict, addr: int, candidates: tuple[str, ...]) -> str | None:
    hit = next((r[1] for r in img.get("data", []) if int(r[0]) == addr), None)
    if hit is not None:
        return hit
    txts = [(decomp / u["file"]).read_text(errors="replace") for u in img.get("units", [])]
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
    decomp: Path, area_imgs: dict[int, list[dict]], bindings: dict[str, list[tuple[str, str]]]
) -> None:
    a2 = decomp / "src/engine/slus/actor_owner_run_data_2.c"
    if not a2.is_file():
        return
    m_al = re.search(r"g_AreaLoads\[AREA_COUNT\]\s*=\s*\{([^}]+)\}", a2.read_text())
    if not m_al:
        return
    for aid, sym in enumerate(re.findall(r"&(D_801[0-9A-Fa-f]+)", m_al.group(1))):
        addr = int(sym[2:], 16)
        for img in area_imgs.get(aid, []):
            hit = _find_area_var(decomp, img, addr, ("g_AreaLoad", sym))
            if hit is not None:
                _add_window_binding(bindings, img["id"], sym, hit)
                break


def _collect_worldmap_windows(
    decomp: Path, area_imgs: dict[int, list[dict]], bindings: dict[str, list[tuple[str, str]]]
) -> None:
    d0 = decomp / "src/engine/game/00/data.c"
    if not d0.is_file():
        return
    area_ids = _scan_area_id_constants(decomp)
    m_wm = re.search(
        r"g_WorldMapRegions\[WORLD_MAP_REGION_COUNT\]\s*=\s*\{(.*?)\n\};", d0.read_text(), re.S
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
                _add_window_binding(bindings, img["id"], sym, hit)
                break


def _collect_window_bindings(decomp: Path, manifest: dict) -> dict[str, list[tuple[str, str]]]:
    area_imgs: dict[int, list[dict]] = {}
    for img in manifest["images"]:
        m = re.search(r"/area(\d{3})/", img["id"])
        if m:
            area_imgs.setdefault(int(m.group(1)), []).append(img)
    bindings = {k: list(v) for k, v in KNOWN_WINDOW_BINDINGS.items()}
    _collect_area_load_windows(decomp, area_imgs, bindings)
    _collect_worldmap_windows(decomp, area_imgs, bindings)
    return bindings


def _read_with_inc_c(path: Path, decomp_src: Path, seen: set[Path] | None = None) -> str:
    seen = seen if seen is not None else set()
    rp = path.resolve()
    if rp in seen or not rp.is_file():
        return ""
    seen.add(rp)
    txt = rp.read_text(errors="replace")
    extras = []
    for inc in re.findall(r'(?m)^#include\s+"([^"]+\.inc\.c)"', txt):
        for cand in (rp.parent / inc, decomp_src / inc):
            if cand.is_file():
                extras.append(_read_with_inc_c(cand, decomp_src, seen))
                break
    return txt + ("\n" + "\n".join(extras) if extras else "")


def _scan_unit_defs(
    path: Path, decomp_src: Path | None = None
) -> tuple[set[str], set[str], set[str], set[str]]:
    raw = (
        _read_with_inc_c(path, decomp_src)
        if decomp_src is not None
        else path.read_text(errors="replace")
    )
    txt = strip_comments(raw)
    static_fns = set(STATIC_FN_RE.findall(txt))
    undef_syms = set(UNDEF_RE.findall(txt))
    ext_fns = {n for n in EXT_FN_RE.findall(txt) if n not in static_fns and n not in C_KW}
    ext_vars = {
        n
        for n in (set(EXT_VAR_RE.findall(txt)) | set(FN_PTR_VAR_RE.findall(txt)))
        if n not in static_fns and n not in ext_fns and n not in C_KW
    }
    return ext_fns, ext_vars, static_fns, undef_syms


def _subseg_end(sub_ends: list[tuple[int, int]], addr: int, fallback: int) -> int:
    for s0, s1 in sub_ends:
        if s0 <= addr < s1:
            return s1
    return fallback


def _build_defined_spans(
    img: dict,
    all_defined: set[str],
    is_res: bool,
    global_data_by_sym: dict[str, tuple[int, int]],
) -> tuple[list[tuple[int, str, int]], list[tuple[int, int, str]]]:
    sub_ends = [
        (int(s[0]), int(s[1]))
        for s in img.get("subsegments", [])
        if s[2] in (".data", ".rodata", "data", "rodata")
    ]
    row_map: dict[str, tuple[int, int]] = {}
    for r in img.get("data", []):
        a, s, sz = int(r[0]), r[1], int(r[2]) if len(r) > 2 else 0
        prev = row_map.get(s)
        if prev is None or sz > prev[1]:
            row_map[s] = (a, sz)
    if is_res:
        for sym in all_defined:
            if sym in global_data_by_sym:
                ga, gsz = global_data_by_sym[sym]
                prev = row_map.get(sym)
                if prev is None or gsz > prev[1]:
                    row_map[sym] = (ga, gsz)
    for sym in all_defined:
        if sym not in row_map:
            m = DATA_ADDR_RE.match(sym)
            if m:
                row_map[sym] = (int(m.group(1), 16), 0)
    data_rows = sorted((a, s, sz) for s, (a, sz) in row_map.items())
    defined_rows = [(a, s, sz) for a, s, sz in data_rows if s in all_defined]
    spans: list[tuple[int, int, str]] = []
    for idx, (addr, sym, sz) in enumerate(defined_rows):
        nxt = (
            defined_rows[idx + 1][0]
            if idx + 1 < len(defined_rows)
            else _subseg_end(sub_ends, addr, addr + 0x400)
        )
        end = min(nxt, _subseg_end(sub_ends, addr, nxt)) if sz == 0 else addr + sz
        if end > addr:
            spans.append((addr, end, sym))
    return data_rows, spans


def _candidate_sub_aliases(
    img: dict,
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
    for row in img.get("ptr_aliases", []):
        if len(row) >= 2 and row[1] not in all_defined and row[1] not in skip:
            cands.setdefault(row[1], int(row[0]))
    return cands


def _collect_sub_aliases(
    decomp: Path,
    manifest: dict,
    res_set: set[str],
    window_syms: set[str],
    global_refs: set[str],
    sdk: set[str],
) -> tuple[dict[str, list[tuple[str, str, int]]], dict[str, dict[str, list[tuple[str, str, int]]]]]:
    ov_sub: dict[str, list[tuple[str, str, int]]] = {}
    res_sub: dict[str, dict[str, list[tuple[str, str, int]]]] = {}
    decomp_src = decomp / "src"
    skip = window_syms | sdk

    global_data_by_sym: dict[str, tuple[int, int]] = {}
    for img in manifest["images"]:
        for r in img.get("data", []):
            a, s, sz = int(r[0]), r[1], int(r[2]) if len(r) > 2 else 0
            prev = global_data_by_sym.get(s)
            if prev is None or sz > prev[1]:
                global_data_by_sym[s] = (a, sz)

    for img in manifest["images"]:
        img_id = img["id"]
        if img_id == "exe/logo":
            continue
        units = [u for u in img.get("units", []) if not u["key"].startswith(SDK_PREFIX)]
        if not units:
            continue
        is_res = img_id in res_set
        unit_vars: dict[str, set[str]] = {}
        all_defined: set[str] = set()
        img_refs: set[str] = set()
        for u in units:
            p = decomp / u["file"]
            txt = strip_comments(_read_with_inc_c(p, decomp_src))
            img_refs.update(IDENT_RE.findall(txt))
            ef, ev, sf, _ = _scan_unit_defs(p, decomp_src)
            sv = {
                n
                for n in STATIC_VAR_RE.findall(txt)
                if n not in sf and n not in ef and n not in C_KW
            }
            unit_vars[p.as_posix()] = ev | sv
            all_defined.update(ev | sv)

        data_rows, spans = _build_defined_spans(img, all_defined, is_res, global_data_by_sym)
        if not spans:
            continue
        cands = _candidate_sub_aliases(
            img, data_rows, all_defined, skip, img_refs, global_refs, is_res, global_data_by_sym
        )
        for sym, addr in sorted(cands.items()):
            for start, end, parent in spans:
                if start <= addr < end and sym != parent:
                    off = addr - start
                    if is_res:
                        owner_f = next((fp for fp, ev in unit_vars.items() if parent in ev), None)
                        if owner_f is not None:
                            res_sub.setdefault(img_id, {}).setdefault(owner_f, []).append(
                                (sym, parent, off)
                            )
                    else:
                        ov_sub.setdefault(img_id, []).append((sym, parent, off))
                    break
    return ov_sub, res_sub


def _needed_trampoline_map(
    manifest: dict,
    res_set: set[str],
    sdk: set[str],
    ext_called_ov_funcs: set[str] | None = None,
) -> dict[str, int]:
    res_funcs: set[str] = set()
    ov_funcs: dict[str, int] = {}
    ov_addrs: set[int] = set()
    for img in manifest["images"]:
        if img["id"] == "exe/logo":
            continue
        if img["id"] in res_set:
            res_funcs.update(fn for _, _, fn in img.get("funcs", []))
        else:
            for a, _, fn in img.get("funcs", []):
                ov_funcs.setdefault(fn, int(a))
                ov_addrs.add(int(a))

    blocked = res_funcs | sdk
    needed = {fn: int(a) for a, fn in manifest.get("code_trampolines", []) if fn not in blocked}
    for img in manifest["images"]:
        if img["id"] == "exe/logo":
            continue
        for row in img.get("imports", []):
            a, name = int(row[0]), row[1]
            if name not in blocked and (name in ov_funcs or a in ov_addrs):
                needed.setdefault(name, a)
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
    unpref_funcs, pref_funcs = [], []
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

    unpref_vars, pref_vars = [], []
    for vr in sorted(ev_all):
        if vr in sdk or vr in res_defined:
            continue
        ext_ref = vr in res_refs or any(o != img_id for o in all_ov_refs.get(vr, ()))
        is_unpref = ext_ref and len(var_owners.get(vr, ())) == 1 and vr not in all_window_syms
        (unpref_vars if is_unpref else pref_vars).append(vr)
    return unpref_funcs, pref_funcs, unpref_vars, pref_vars


def _append_overlay_sub_aliases(
    sub_list: list[tuple[str, str, int]],
    pref: str,
    pref_set: set[str],
    sym_prefix: str,
    split_var_map: dict[str, str],
    split_win_lines: dict[str, list[str]],
    tu_lines: list[str],
) -> None:
    anchored: set[str] = set()
    for sub_sym, parent, off in sorted(sub_list):
        p_sym = f"{pref}{parent}" if parent in pref_set else parent
        rhs = f"{sym_prefix}{p_sym}" if off == 0 else f"{sym_prefix}{p_sym} + 0x{off:X}"
        asm_lines = format_alias_asm(f"{pref}{sub_sym}", rhs, off, sym_prefix, is_global=True)
        target = (
            split_win_lines.setdefault(split_var_map[parent], [])
            if parent in split_var_map
            else tu_lines
        )
        if parent not in anchored:
            anchored.add(parent)
            target.append(
                f"static const void* const bof3_sub_anchor_{parent} __attribute__((used)) = (const void*)&{parent};"
            )
        target.extend(asm_lines)


def _emit_overlay_unity_tu(
    decomp: Path,
    img: dict,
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
) -> tuple[dict, str]:
    img_id = img["id"]
    pref = overlay_prefix(img_id)
    decomp_src = decomp / "src"
    ef_all, ev_all, sf_all, ud_all = unit_info

    local_macros: set[str] = set()
    for u in img["units"]:
        for h in (decomp / u["file"]).parent.glob("*.h"):
            local_macros.update(
                re.findall(r"(?m)^#define\s+([A-Za-z_]\w*)\b", h.read_text(errors="replace"))
            )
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
        fn: f"{pref}slot_{fn}"
        for a, _, fn in img.get("funcs", [])
        if fn in sf_all and int(a) in needed_addrs
    }

    prefix_hdr = [f"/* Generated by tools/gen.py for {img_id}; never edit. */"]
    prefix_hdr += [f"#define {s} {pref}{s}" for s in sorted(set(pref_funcs) | set(pref_vars))]
    for s in sorted(sub_names):
        prefix_hdr += [f"#ifndef {s}", f"#define {s} {pref}{s}", "#endif"]
    prefix_hdr.append("")

    active = [u for u in img["units"] if not u["key"].startswith(SDK_PREFIX)]
    split_units = [
        u
        for u in active
        if len(active) > 1
        and (
            Path(u["file"]).name == "overlay_header.c"
            or (img_id == "emi/world03/area125/13" and Path(u["file"]).name == "overlay_data.c")
            or (img_id == "emi/world03/area151/13" and Path(u["file"]).name == "overlay_data_2.c")
        )
    ]
    unity_units = sorted(
        (u for u in active if u not in split_units),
        key=lambda u: (1 if Path(u["file"]).name.startswith("overlay_data") else 0, u["file"]),
    )

    inc_dirs: list[str] = []
    for u in active:
        for inc in [*u.get("includes", []), (decomp / u["file"]).parent.as_posix()]:
            p_inc = (decomp / inc).as_posix() if not Path(inc).is_absolute() else inc
            if p_inc not in inc_dirs:
                inc_dirs.append(p_inc)

    tu_lines = [
        *prefix_hdr,
        *(f'#include "{(decomp / u["file"]).as_posix()}"' for u in unity_units),
    ]
    if static_slots or win_list or sub_list:
        tu_lines.append("")
    for fn, slot_name in sorted(static_slots.items()):
        tu_lines.append(f"const void* const {slot_name} = (const void*)&{fn};")

    split_var_map: dict[str, str] = {}
    for su in split_units:
        _, su_ev, _, _ = _scan_unit_defs(decomp / su["file"], decomp_src)
        for v in su_ev:
            split_var_map[v] = Path(su["file"]).stem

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

    _append_overlay_sub_aliases(
        sub_list, pref, set(pref_vars), sym_prefix, split_var_map, split_win_lines, tu_lines
    )

    slug = img_id.removeprefix("emi/").replace("/", "_")
    tu_path = ov_dir / f"ov_{slug}.c"
    write_if_changed(tu_path, "\n".join(tu_lines) + "\n")
    tu_files = [tu_path.as_posix()]
    for su in split_units:
        stem = Path(su["file"]).stem
        su_path = ov_dir / f"ov_{slug}__{stem}.c"
        su_lines = [
            *prefix_hdr,
            f'#include "{(decomp / su["file"]).as_posix()}"',
            *split_win_lines.get(stem, []),
        ]
        write_if_changed(su_path, "\n".join(su_lines) + "\n")
        tu_files.append(su_path.as_posix())

    meta = {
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
    decomp: Path, ov_images: list[dict]
) -> tuple[
    dict[str, tuple[set[str], set[str], set[str], set[str]]],
    dict[str, list[str]],
    dict[str, list[str]],
    dict[str, set[str]],
]:
    decomp_src = decomp / "src"
    ov_unit_info: dict[str, tuple[set[str], set[str], set[str], set[str]]] = {}
    func_owners: dict[str, list[str]] = {}
    var_owners: dict[str, list[str]] = {}
    all_ov_refs: dict[str, set[str]] = {}

    for img in ov_images:
        img_id = img["id"]
        ef_all: set[str] = set()
        ev_all: set[str] = set()
        sf_all: set[str] = set()
        ud_all: set[str] = set()
        refs: set[str] = set()
        seen_dirs: set[Path] = set()
        for u in img["units"]:
            if u["key"].startswith(SDK_PREFIX):
                continue
            p = decomp / u["file"]
            ef, ev, sf, ud = _scan_unit_defs(p, decomp_src)
            ef_all.update(ef)
            ev_all.update(ev)
            sf_all.update(sf)
            ud_all.update(ud)
            refs.update(IDENT_RE.findall(_read_with_inc_c(p, decomp_src)))
            if p.parent not in seen_dirs:
                seen_dirs.add(p.parent)
                for h in p.parent.glob("*.h"):
                    refs.update(IDENT_RE.findall(h.read_text(errors="replace")))
        for _, _, fn in img.get("funcs", []):
            if fn not in sf_all:
                ef_all.add(fn)
        ov_unit_info[img_id] = (ef_all, ev_all, sf_all, ud_all)
        for fn in ef_all:
            func_owners.setdefault(fn, []).append(img_id)
        for vr in ev_all:
            var_owners.setdefault(vr, []).append(img_id)
        for r in refs:
            all_ov_refs.setdefault(r, set()).add(img_id)
    return ov_unit_info, func_owners, var_owners, all_ov_refs


def _emit_resident_groups(
    decomp: Path,
    gen_dir: Path,
    res_units: list[tuple[str, dict]],
    res_sub_aliases: dict[str, dict[str, list[tuple[str, str, int]]]],
    sym_prefix: str,
) -> list[str]:
    res_groups: dict[tuple[str, tuple[str, ...]], list[str]] = {}
    sub_dir = gen_dir / "sub_aliases"
    for img_id, u in res_units:
        src_path = (decomp / u["file"]).as_posix()
        aliases = res_sub_aliases.get(img_id, {}).get(src_path, [])
        if aliases:
            w_lines = [
                f"/* Generated by tools/gen.py; sub-field aliases for {Path(src_path).name}. */",
                f'#include "{src_path}"',
            ]
            anchored: set[str] = set()
            for sub_sym, parent, off in sorted(aliases):
                if parent not in anchored:
                    anchored.add(parent)
                    w_lines.append(
                        f"static const void* const bof3_sub_anchor_{parent} __attribute__((used)) = (const void*)&{parent};"
                    )
                rhs = f"{sym_prefix}{parent}" if off == 0 else f"{sym_prefix}{parent} + 0x{off:X}"
                w_lines.extend(format_alias_asm(sub_sym, rhs, off, sym_prefix, is_global=True))
            w_path = sub_dir / f"res_{Path(src_path).name}"
            write_if_changed(w_path, "\n".join(w_lines) + "\n")
            compile_file = w_path.as_posix()
        else:
            compile_file = src_path

        incs = [(decomp / i).as_posix() for i in u.get("includes", [])] or [
            (decomp / "src").as_posix(),
            (decomp / "include").as_posix(),
            Path(src_path).parent.as_posix(),
        ]
        res_groups.setdefault((img_id, tuple(f"-I{i}" for i in incs)), []).append(compile_file)

    return [
        f"resident_{res_n}|{img_id}|{';'.join(opts_t)}|{';'.join(files)}"
        for res_n, ((img_id, opts_t), files) in enumerate(sorted(res_groups.items()), start=1)
    ]


def cmd_units(args: argparse.Namespace) -> None:
    decomp = args.decomp.resolve()
    decomp_src = decomp / "src"
    manifest = load_manifest(decomp)
    sdk = sdk_names(decomp, manifest)
    res_set = set(args.image)
    sym_prefix = args.sym_prefix

    window_bindings = _collect_window_bindings(decomp, manifest)
    all_window_syms = {w for lst in window_bindings.values() for w, _ in lst}

    res_defined: set[str] = set()
    res_refs: set[str] = set()
    res_units: list[tuple[str, dict]] = []
    ov_images: list[dict] = []
    for img in manifest["images"]:
        img_id = img["id"]
        if img_id == "exe/logo":
            continue
        units = [u for u in img.get("units", []) if not u["key"].startswith(SDK_PREFIX)]
        if img_id in res_set:
            for u in units:
                p = decomp / u["file"]
                res_units.append((img_id, u))
                ef, ev, _, _ = _scan_unit_defs(p, decomp_src)
                res_defined.update(ef | ev)
                res_refs.update(IDENT_RE.findall(_read_with_inc_c(p, decomp_src)))
        elif args.overlays and units:
            ov_images.append(img)

    for h_root in (decomp / "include", decomp / "src" / "overlays"):
        if h_root.is_dir():
            for h in h_root.rglob("*.h"):
                res_refs.update(IDENT_RE.findall(h.read_text(errors="replace")))

    ov_unit_info, func_owners, var_owners, all_ov_refs = _scan_overlay_images(decomp, ov_images)
    ext_called_ov = {fn for fn in (res_refs | set(all_ov_refs)) if FUNC_ADDR_RE.match(fn)}
    for img in ov_images:
        img_id = img["id"]
        for _, _, fn in img.get("funcs", []):
            if fn in res_refs or any(o != img_id for o in all_ov_refs.get(fn, ())):
                ext_called_ov.add(fn)
    needed_tramps = _needed_trampoline_map(manifest, res_set, sdk, ext_called_ov)

    ov_sub_aliases, res_sub_aliases = _collect_sub_aliases(
        decomp, manifest, res_set, all_window_syms, res_refs | set(all_ov_refs), sdk
    )

    ov_meta: dict[str, dict] = {}
    lines: list[str] = []
    for img in ov_images:
        img_id = img["id"]
        meta, line = _emit_overlay_unity_tu(
            decomp,
            img,
            args.gen / "overlays",
            ov_unit_info[img_id],
            func_owners,
            var_owners,
            res_defined,
            res_refs,
            all_ov_refs,
            needed_tramps,
            all_window_syms,
            window_bindings.get(img_id, []),
            ov_sub_aliases.get(img_id, []),
            sdk,
            sym_prefix,
        )
        ov_meta[img_id] = meta
        lines.append(line)

    lines.extend(_emit_resident_groups(decomp, args.gen, res_units, res_sub_aliases, sym_prefix))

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


def _decl_from_layout(name: str, info: dict) -> str:
    if name in ("D_80148A50", "D_8018E268"):
        return f"u8 {name}[SND_SEQ_STATE_SIZE];"
    t = info["type"]
    if "[" in t:
        base, dims = t.split("[", 1)
        return f"{base.strip()} {name}[{dims};"
    return f"{t} {name};"


def _resolve_grown_subfield(addr: int, layouts: dict[str, dict]) -> tuple[str, int | str] | None:
    for cname, info in layouts.items():
        base_addr, ps1_size = int(info["addr"]), int(info["size"])
        if not (base_addr <= addr < base_addr + ps1_size):
            continue
        off = addr - base_addr
        if off == 0 or info.get("kind", "") == "bytes":
            return cname, off
        dims = info.get("dims", [])
        elem_size = int(info.get("elem_size", 0))
        fields = info.get("fields", [])
        base_type = info["type"].split("[", 1)[0].strip()

        parts: list[str] = []
        rem = off
        if elem_size > 0 and dims:
            idx, rem = divmod(rem, elem_size)
            if idx:
                sz_expr = (
                    "sizeof(void*)" if info.get("kind") == "ptr_array" else f"sizeof({base_type})"
                )
                parts.append(f"{idx} * {sz_expr}")
        if rem > 0 and fields:
            best_f = max(((int(fo), fn) for fo, fn in fields if int(fo) <= rem), default=None)
            if best_f is not None:
                parts.append(f"offsetof({base_type}, {best_f[1]})")
                rem -= best_f[0]
        if rem:
            parts.append(f"0x{rem:X}")
        return cname, " + ".join(parts) if parts else 0
    return None


def _resolve_bss_target(
    addr: int,
    layouts: dict[str, dict],
    extra_grown: dict[str, tuple[int, int]],
    scratchpad_layout: dict | None = None,
) -> tuple[str, int | str] | None:
    if 0x1F800000 <= addr < 0x1F800400:
        if scratchpad_layout is not None and addr >= 0x1F800010:
            hit = _resolve_grown_subfield(addr, {"bof3_psx_scratchpad": scratchpad_layout})
            if hit is not None:
                return hit
        return "bof3_psx_scratchpad", addr - 0x1F800000
    if 0x80010000 <= addr < 0x80140000:
        return "bof3_psx_arenas", addr - 0x80010000
    for cname, (base_addr, ps1_size) in extra_grown.items():
        if base_addr <= addr < base_addr + ps1_size:
            return cname, addr - base_addr
    hit = _resolve_grown_subfield(addr, layouts)
    if hit is not None:
        return hit
    for start, end, slab, _ in BSS_SLABS:
        if start <= addr < end:
            return slab, addr - start
    return None


def _collect_bss_aliases(
    decomp: Path,
    manifest: dict,
    bss_layouts: dict[str, dict],
    extra_map: dict[str, tuple[int, int]],
    sp_layout: dict | None,
    seen_syms: set[str],
) -> list[tuple[str, str, int | str]]:
    entries: list[tuple[str, str, int | str]] = [("g_ScratchPad", "bof3_psx_scratchpad", 0)]
    seen_syms.add("g_ScratchPad")

    def try_add(sym: str, addr: int) -> None:
        if sym in seen_syms:
            return
        target = _resolve_bss_target(addr, bss_layouts, extra_map, sp_layout)
        if target is not None:
            entries.append((sym, target[0], target[1]))
            seen_syms.add(sym)

    for info in sorted(
        manifest.get("aliases", {}).values(), key=lambda r: (int(r["addr"]), r["symbol"])
    ):
        try_add(info["symbol"], int(info["addr"]))
    for addr_raw, sym in sorted(manifest.get("addr_data_symbols", [])):
        try_add(sym, int(addr_raw))
    for img in manifest["images"]:
        if img["id"] == "exe/logo":
            continue
        for row in img.get("data", []):
            try_add(row[1], int(row[0]))
    for base in (decomp / "include", decomp / "src"):
        for f in base.rglob("*.[ch]"):
            for sym, hex_a in SPELLED_EXTRA_RE.findall(f.read_text(errors="replace")):
                try_add(sym, int(hex_a, 16))
    return entries


def _emit_resident_bss_c(
    out_path: Path,
    decomp: Path,
    manifest: dict,
    ov_meta: dict[str, dict],
    res_defined: set[str],
    window_syms: list[str],
    tramp_names: set[str],
    extra_skip: set[str],
    sym_prefix: str,
) -> None:
    layouts: dict[str, dict] = manifest.get("grown_struct_layouts", {})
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
        and int(v["addr"]) != 0x1F800000
    }
    extra_map = {cname: (addr, sz) for addr, sz, cname, _ in EXTRA_GROWN_BSS}
    seen_syms = (
        set(res_defined)
        | set(bss_layouts)
        | set(extra_map)
        | set(window_syms)
        | set(tramp_names)
        | ov_defined
        | extra_skip
        | {"g_AreaCellPrims", "D_80150000", "D_8016432C"}
    )
    alias_entries = _collect_bss_aliases(
        decomp, manifest, bss_layouts, extra_map, layouts.get("g_ScratchPad"), seen_syms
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
    for _, _, cname, decl in EXTRA_GROWN_BSS:
        lines.append(f"{decl.rstrip(';')} BOF3_BSS_SLAB_ATTR = {{0}};")
        grown_region_names.append(cname)
    for cname, info in sorted(bss_layouts.items(), key=lambda kv: int(kv[1]["addr"])):
        init = "0" if info.get("kind") == "ptr" else "{0}"
        lines.append(f"{_decl_from_layout(cname, info).rstrip(';')} BOF3_BSS_SLAB_ATTR = {init};")
        grown_region_names.append(cname)

    if window_syms:
        lines += ["", *(f"extern uint8_t {w}[0x{WINDOW_SLOT_BYTES:X}];" for w in window_syms)]

    lines += [
        "",
        "typedef struct Bof3StateRegion {",
        "    void* ptr;",
        "    size_t size;",
        "    void* const* ptr_slot;",
        "    const size_t* size_slot;",
        "} Bof3StateRegion;",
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

    p = sym_prefix
    expr_aliases: list[tuple[str, str, str]] = []
    for sym, base, offset in alias_entries:
        if isinstance(offset, int):
            rhs = f"{p}{base}" if offset == 0 else f"{p}{base} + 0x{offset:X}"
            lines.extend(format_alias_asm(sym, rhs, offset, sym_prefix, is_global=True))
        elif offset == "0":
            lines.extend(format_alias_asm(sym, f"{p}{base}", 0, sym_prefix, is_global=True))
        else:
            expr_aliases.append((sym, base, offset))

    if expr_aliases:
        lines += ["", "static __attribute__((used)) void bof3_emit_grown_aliases(void) {"]
        for sym, base, expr in expr_aliases:
            lines += [
                "#ifdef __APPLE__",
                f'    __asm__(".globl {p}{sym}\\n.alt_entry {p}{sym}\\n.set {p}{sym}, {p}{base} + %c0\\n" :: "i"({expr}));',
                "#else",
                f'    __asm__(".globl {p}{sym}\\n.set {p}{sym}, {p}{base} + %c0\\n" :: "i"({expr}));',
                "#endif",
            ]
        lines.append("}")
    lines.append("")
    write_if_changed(out_path, "\n".join(lines))


def _collect_prototypes(decomp: Path) -> dict[str, tuple[str, str]]:
    protos: dict[str, tuple[str, str]] = {}
    for base in (decomp / "include", decomp / "src"):
        for h in sorted(base.rglob("*.h")):
            txt = strip_comments(h.read_text(errors="replace"))
            for ret, name, params in C_PROTO_RE.findall(txt):
                ret_c = " ".join(ret.split())
                if any(k in ret_c.split() for k in ("typedef", "return", "else", "static")):
                    continue
                protos.setdefault(name, (ret_c, " ".join(params.split()) or "void"))
    return protos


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


def _emit_overlays_inl_and_cpp(
    gen_dir: Path,
    manifest: dict,
    res_set: set[str],
    res_defined: set[str],
    ov_meta: dict[str, dict],
    addr_to_slot: dict[int, int],
    window_syms: list[str],
) -> None:
    ext_funcs: set[str] = set()
    ext_slots: set[str] = set()
    ext_dsz: set[str] = set()
    inl_arrays: list[str] = []
    inl_images: list[str] = []

    for img_idx, img in enumerate(manifest["images"]):
        img_id = img["id"]
        if img_id == "exe/logo":
            continue
        is_res = img_id in res_set
        info = ov_meta.get(img_id, {})
        pref = info.get("prefix", "")
        pref_f = set(info.get("funcs", []))
        unpref_f = set(info.get("unprefixed_funcs", []))
        static_slots: dict[str, str] = info.get("static_fn_slots", {})

        fn_rows: list[str] = []
        for a, sz, fn in img.get("funcs", []):
            addr = int(a)
            slot_expr = (
                f"&g_OverlaySlots[{addr_to_slot[addr]}]"
                if (not is_res and addr in addr_to_slot)
                else "nullptr"
            )
            native_expr, nslot_expr = "nullptr", "nullptr"
            if is_res and fn in res_defined:
                ext_funcs.add(fn)
                native_expr = f"reinterpret_cast<const void*>(&{fn})"
            elif not is_res and fn in static_slots:
                ext_slots.add(static_slots[fn])
                nslot_expr = f"&{static_slots[fn]}"
            elif not is_res and fn in unpref_f:
                ext_funcs.add(fn)
                native_expr = f"reinterpret_cast<const void*>(&{fn})"
            elif not is_res and fn in pref_f:
                cname = f"{pref}{fn}"
                ext_funcs.add(cname)
                native_expr = f"reinterpret_cast<const void*>(&{cname})"
            fn_rows.append(
                f'    {{0x{addr:08X}U, 0x{int(sz):X}U, "{fn}", {native_expr}, {nslot_expr}, {slot_expr}}},'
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

        code = img.get("code") or [int(img.get("load", 0)), int(img.get("load", 0))]
        f_span = f"kFuncs_{img_idx}" if fn_rows else "{}"
        b_span = f"kBinds_{img_idx}" if bind_rows else "{}"
        inl_images.append(
            f'    {{"{img_id}", "{img.get("disc_id", "")}", {f_span}, {b_span}, {{}}, '
            f"0x{int(img.get('load', 0)):08X}U, 0x{int(img.get('module_id') or 0):08X}U, "
            f"0x{int(code[0]):08X}U, 0x{int(code[1]):08X}U}},"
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
        '#include "engine/images.h"',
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
    meta_blob = json.loads((args.gen / "ov_meta.json").read_text())
    ov_meta: dict[str, dict] = meta_blob["overlays"]
    needed_tramps = {k: int(v) for k, v in meta_blob["trampolines"].items()}

    res_defined: set[str] = set()
    for img in manifest["images"]:
        if img["id"] in res_set:
            for u in img.get("units", []):
                if not u["key"].startswith(SDK_PREFIX):
                    ef, ev, _, _ = _scan_unit_defs(decomp / u["file"], decomp_src)
                    res_defined.update(ef | ev)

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
    protos = _collect_prototypes(decomp)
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


def cmd_check_symbols(args: argparse.Namespace) -> int:
    decomp = args.decomp.resolve()
    manifest = load_manifest(decomp)
    ov_meta: dict[str, dict] = json.loads((args.gen / "ov_meta.json").read_text())["overlays"]
    sdk = sdk_names(decomp, manifest)

    nm = args.nm or shutil.which("nm")
    if not nm:
        sys.exit("nm executable not found")
    proc = subprocess.run([nm, "-g", str(args.binary)], capture_output=True, text=True, check=False)
    if proc.returncode != 0:
        sys.exit(f"{nm} -g {args.binary} failed: {proc.stderr.strip()}")
    defined: set[str] = set()
    for line in proc.stdout.splitlines():
        parts = line.split()
        if len(parts) < 2 or parts[-2] == "U":
            continue
        name = parts[-1]
        if args.sym_prefix and name.startswith(args.sym_prefix):
            name = name[len(args.sym_prefix) :]
        defined.add(name)

    errors: list[str] = []
    checked = 0
    for img in manifest["images"]:
        img_id = img["id"]
        if img_id in RESIDENT_DEFAULT or img_id not in ov_meta:
            continue
        info = ov_meta[img_id]
        pref = info["prefix"]
        pref_f = set(info.get("funcs", []))
        unpref_f = set(info.get("unprefixed_funcs", []))
        slots = info.get("static_fn_slots", {})
        for _, _, fn in img.get("funcs", []):
            if fn in sdk:
                continue
            exp = slots.get(fn) or (fn if fn in unpref_f else (pref + fn if fn in pref_f else None))
            if exp is not None:
                checked += 1
                if exp not in defined:
                    errors.append(f"missing linked symbol {exp} for {img_id}:{fn}")
    if errors:
        for e in errors[:25]:
            sys.stderr.write(f"symbol_check: {e}\n")
        return 1
    print(f"symbol_check: {len(ov_meta)} overlays, {checked} linked symbols verified")
    return 0


def cmd_lint(args: argparse.Namespace) -> int:
    build = args.build.resolve()
    commands = json.loads((build / "compile_commands.json").read_text())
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
            [*CLANG_TIDY, "-p", str(build), "--quiet", source], capture_output=True, text=True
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
