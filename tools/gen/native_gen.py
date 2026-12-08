#!/usr/bin/env python3
"""Native 64-bit codegen for resident BSS, overlay prefix headers, trampolines, and dispatch."""

from __future__ import annotations

import json
import re
from collections import defaultdict
from pathlib import Path

import images as image_headers
from units import load_manifest

COMMENT_RE = re.compile(r"/\*.*?\*/", re.S)
INC_C_RE = re.compile(r'^\s*#\s*include\s*"([^"]+\.c)"', re.M)
VAR_DEF_RE = re.compile(
    r"^(?![ \t#}])((?:PORT\s*\([^)]*\)\s*)?[A-Za-z_](?:PORT\s*\([^)]*\)|[^\n;{}()])*?\b([A-Za-z_][A-Za-z0-9_]*)\s*(?:\[[^\]]*\]\s*)*(?:(?:ALIGNED|PACKED)\s*(?:\([^)]*\))?\s*)*(?:=|;))",
    re.M,
)
FN_PTR_VAR_RE = re.compile(
    r"^(?![ \t#}])([A-Za-z_][^\n;{}]*?\(\s*\*\s*([A-Za-z_][A-Za-z0-9_]*)\s*(?:\[[^\]]*\])?\s*\)\s*\([^)]*\)(?:\s*(?:ALIGNED|PACKED)\s*(?:\([^)]*\))?)*\s*(?:=|;))",
    re.M,
)
STATIC_FN_RE = re.compile(
    r"^\s*(?:(?:MATCH|NONMATCH)\s+)?static\s+[^;{}]*?\b([A-Za-z_][A-Za-z0-9_]*)\s*\(",
    re.M,
)
FN_BODY_RE = re.compile(
    r"^[ \t]*(?:(?:MATCH|NONMATCH)\s+)?(?:(?:static|inline|const|volatile|struct|unsigned|signed|enum|union)\s+)*"
    r"[A-Za-z_][A-Za-z0-9_*\s]*?\b([A-Za-z_][A-Za-z0-9_]*)\s*\([^;{}]*\)\s*\{",
    re.M,
)
UNDEF_RE = re.compile(r"^\s*#\s*undef\s+([A-Za-z_][A-Za-z0-9_]*)", re.M)
_NON_DEF_VAR_RE = re.compile(
    r"\b(?:extern|typedef|return|if|else|for|while|switch|goto|case|default)\b"
)
EXTENDED_D_RE = re.compile(r"\b((?:[A-Z][A-Z0-9]*_)*D_([0-9A-F]{8})(?:_[A-Za-z0-9]+)?)\b")
PROTO_RE = re.compile(
    r"^\s*(?:extern\s+)?([A-Za-z_][A-Za-z0-9_*\s]+?)\b([A-Za-z_][A-Za-z0-9_]*)\s*\(([^;{}]*)\)\s*;",
    re.M,
)
D_ADDR_RE = re.compile(r"^D_([0-9A-F]{8})$")
GAP_ADDR_RE = re.compile(r"^s_gap_([0-9A-Fa-f]{8})$")
FUNC_ADDR_RE = re.compile(r"^func_([0-9A-F]{8})$")

PORT_RESIDENT_FUNCS: frozenset[str] = frozenset()

WINDOW_SLOT_BYTES = 0x400
_AREA_LOAD_BASE = 0x801F2C00
_AREA_LOAD_DEF_RE = re.compile(r"^\s*((?:static\s+|const\s+)*)AreaLoad\s+([A-Za-z_]\w*)\b", re.M)

# Upstream workarounds retired: fixed in bof3-decomp D7a/D7b/D7c.
RESIDENT_ADDR_MACRO_WRAPS: dict[str, tuple[str, str, str]] = {}
RESIDENT_PORTABLE_OVERRIDES: dict[str, str] = {}
RESIDENT_SOURCE_PATCHES: dict[str, list[tuple[str, str]]] = {}
SCENA_STATIC_TABLE_BINDINGS: dict[str, tuple[tuple[str, int, str, str], ...]] = {
    "src/overlays/scenario/scena16/00/scene_setup.c": (
        (
            "D_801F8570",
            0x801F8570,
            "&s_SceneEventHandlers[1]",
            "(sizeof(s_SceneEventHandlers) > sizeof(s_SceneEventHandlers[0]) "
            "? sizeof(s_SceneEventHandlers) - sizeof(s_SceneEventHandlers[0]) : 0u)",
        ),
        (
            "D_801F8574",
            0x801F8574,
            "&s_SceneEventHandlers[2]",
            "(sizeof(s_SceneEventHandlers) > (2u * sizeof(s_SceneEventHandlers[0])) "
            "? sizeof(s_SceneEventHandlers) - (2u * sizeof(s_SceneEventHandlers[0])) : 0u)",
        ),
    ),
}


def _resident_table_path(decomp: Path, rel: str, gen_dir: Path | None = None) -> Path:
    if gen_dir is not None:
        wrapped = gen_dir / "resident_wrappers" / f"res_{Path(rel).stem}.c"
        if wrapped.is_file():
            return wrapped
    return decomp / rel


def _exported_overlay_sym(info: dict, var_name: str) -> str | None:
    if var_name in info.get("vars", []):
        return str(info["prefix"]) + var_name
    if var_name in info.get("unprefixed_vars", []):
        return var_name
    return None


def _collect_direct_overlay_bindings(
    units: list[dict],
    ov_meta: dict[str, dict],
    decomp: Path,
    img_dir: Path,
) -> tuple[dict[int, str], dict[str, str]]:
    """Map typed non-static area AreaLoads and world-map point tables to direct C symbols."""
    units_by_img: dict[str, list[Path]] = defaultdict(list)
    for u in units:
        units_by_img[u["image"]].append(Path(u["file"]))

    area_imgs: dict[int, str] = {}
    for img in sorted(ov_meta):
        am = _AREA_IMG_RE.match(img)
        if not am:
            continue
        h = image_headers.load(img_dir, img)
        if h.load == _AREA_LOAD_BASE:
            area_imgs[int(am.group(1))] = img

    direct_area_loads: dict[int, str] = {}
    for aid in _scan_area_load_slots(decomp):
        img = area_imgs.get(aid)
        if img is None:
            continue
        info = ov_meta[img]
        for path in units_by_img.get(img, ()):
            txt = COMMENT_RE.sub(" ", path.read_text(errors="replace"))
            m = _AREA_LOAD_DEF_RE.search(txt)
            if not m or "static" in m.group(1):
                continue
            c_sym = _exported_overlay_sym(info, m.group(2))
            if c_sym is not None:
                direct_area_loads[aid] = c_sym
                break

    direct_worldmap_points: dict[str, str] = {}
    for aid, (slot_sym, _addr) in _scan_world_map_region_slots(decomp).items():
        img = area_imgs.get(aid)
        if img is None:
            continue
        info = ov_meta[img]
        for cand in (
            slot_sym,
            "g_AreaMapPoints",
            f"area{aid:03d}_13_payload",
            f"area{aid:03d}_14_payload",
        ):
            c_sym = _exported_overlay_sym(info, cand)
            if c_sym is not None:
                direct_worldmap_points[slot_sym] = c_sym
                break

    return direct_area_loads, direct_worldmap_points


def _rewrite_area_loads_source(src_text: str, direct_area_loads: dict[int, str]) -> str:
    """Replace D_801Fxxxx entries in g_AreaLoads[...] with direct native AreaLoad symbols."""
    if not direct_area_loads:
        return src_text
    m = re.search(r"(\bg_AreaLoads\[[^\]]+\]\s*=\s*\{)(.*?)(\};)", src_text, re.S)
    if not m:
        return src_text
    entries = [x for x in m.group(2).split(",")]
    used_syms: list[str] = []
    out_entries: list[str] = []
    aid = 0
    for raw_entry in entries:
        stripped = COMMENT_RE.sub(" ", raw_entry).strip()
        if not stripped:
            out_entries.append(raw_entry)
            continue
        c_sym = direct_area_loads.get(aid)
        if c_sym is not None and re.search(r"\bD_801[CEFD][0-9A-F]{4}\b", stripped):
            used_syms.append(c_sym)
            out_entries.append(re.sub(r"\bD_801[CEFD][0-9A-F]{4}\b", c_sym, raw_entry, count=1))
        else:
            out_entries.append(raw_entry)
        aid += 1
    if not used_syms:
        return src_text
    decls = "\n".join(f"extern unsigned char {sym}[];" for sym in sorted(set(used_syms)))
    line_start = src_text.rfind("\n", 0, m.start()) + 1
    rewritten_table = m.group(1) + ",".join(out_entries) + m.group(3)
    return (
        src_text[:line_start]
        + decls
        + "\n"
        + src_text[line_start : m.start()]
        + rewritten_table
        + src_text[m.end() :]
    )


def _rewrite_worldmap_regions_source(src_text: str, direct_worldmap_points: dict[str, str]) -> str:
    """Replace &D_801Fxxxx map_points entries in g_WorldMapRegions[...] with direct symbols."""
    if not direct_worldmap_points:
        return src_text
    m = re.search(r"(\bg_WorldMapRegions\[[^\]]+\]\s*=\s*\{)(.*?)(\};)", src_text, re.S)
    if not m:
        return src_text
    body = m.group(2)
    used_syms: list[str] = []

    def _repl(dm: re.Match[str]) -> str:
        c_sym = direct_worldmap_points.get(dm.group(1))
        if c_sym is None:
            return dm.group(0)
        used_syms.append(c_sym)
        return f"(WorldMapPoint*)&{c_sym}"

    new_body = re.sub(r"&\s*(D_801[CEFD][0-9A-F]{4})\b", _repl, body)
    if not used_syms:
        return src_text
    decls = "\n".join(f"extern unsigned char {sym}[];" for sym in sorted(set(used_syms)))
    line_start = src_text.rfind("\n", 0, m.start()) + 1
    return (
        src_text[:line_start]
        + decls
        + "\n"
        + src_text[line_start : m.start()]
        + m.group(1)
        + new_body
        + m.group(3)
        + src_text[m.end() :]
    )


def write_resident_addr_wrappers(
    units: list[dict],
    gen_dir: Path,
    file_overrides: dict[str, str],
    decomp: Path | None = None,
    ov_meta: dict[str, dict] | None = None,
    img_dir: Path | None = None,
) -> None:
    """Wrap resident units for direct overlay table binding and portable overrides."""
    wrap_dir = gen_dir / "resident_wrappers"
    wrap_dir.mkdir(parents=True, exist_ok=True)
    direct_area_loads: dict[int, str] = {}
    direct_worldmap_points: dict[str, str] = {}
    if decomp is not None and ov_meta and img_dir is not None:
        direct_area_loads, direct_worldmap_points = _collect_direct_overlay_bindings(
            units, ov_meta, decomp, img_dir
        )
    for u in units:
        key = u["key"]
        stem = Path(key).stem
        if key == "src/engine/slus/actor_owner_run_data_2.c" and direct_area_loads:
            orig = u["file"]
            src_text = _rewrite_area_loads_source(Path(orig).read_text(), direct_area_loads)
            wrap_path = wrap_dir / f"res_{stem}.c"
            write_if_changed(wrap_path, src_text)
            file_overrides[orig] = wrap_path.as_posix()
            continue
        if key == "src/engine/game/00/data.c" and direct_worldmap_points:
            orig = u["file"]
            src_text = _rewrite_worldmap_regions_source(
                Path(orig).read_text(), direct_worldmap_points
            )
            wrap_path = wrap_dir / f"res_{stem}.c"
            write_if_changed(wrap_path, src_text)
            file_overrides[orig] = wrap_path.as_posix()
            continue
        override_body = RESIDENT_PORTABLE_OVERRIDES.get(key)
        if override_body is not None:
            wrap_path = wrap_dir / f"res_{stem}.c"
            write_if_changed(wrap_path, override_body)
            file_overrides[u["file"]] = wrap_path.as_posix()
            continue
        patches = RESIDENT_SOURCE_PATCHES.get(u["key"])
        if patches is not None:
            orig = u["file"]
            src_text = Path(orig).read_text()
            for old, new in patches:
                assert old in src_text, f"Missing expected patch target in {u['key']}: {old}"
                src_text = src_text.replace(old, new)
            wrap_path = wrap_dir / f"res_{stem}.c"
            write_if_changed(wrap_path, src_text)
            prev_override = file_overrides.get(orig)
            if prev_override is not None:
                prev_text = Path(prev_override).read_text()
                assert orig in prev_text, f"Cannot compose wrapper {prev_override} with {orig}"
                write_if_changed(Path(prev_override), prev_text.replace(orig, wrap_path.as_posix()))
            else:
                file_overrides[orig] = wrap_path.as_posix()
            continue
        spec = RESIDENT_ADDR_MACRO_WRAPS.get(u["key"])
        if spec is None:
            continue
        hdr, macro, repl = spec
        include_target = file_overrides.get(u["file"], u["file"])
        wrap_path = wrap_dir / f"res_{stem}.c"
        body = (
            f'#include "{hdr}"\n'
            f"#undef {macro}\n"
            f"#define {macro} {repl}\n"
            f'#include "{include_target}"\n'
        )
        write_if_changed(wrap_path, body)
        file_overrides[u["file"]] = wrap_path.as_posix()


# Pointer-bearing / grown-struct resident & battle BSS globals:
# (ps1_base, ps1_size_32bit, c_name, c_decl)
GROWN_GLOBALS: list[tuple[int, int, str, str]] = [
    (
        0x80142CC0,
        56 * 6 * 0x08,
        "g_AreaCellPacketLists",
        "AreaCellPacketList g_AreaCellPacketLists[56][6];",
    ),
    (0x80143B40, 4 * 0x80, "g_SysThreads", "Thread g_SysThreads[SYS_THREAD_COUNT];"),
    (0x80143D40, 0x04, "g_SysCurrentThread", "Thread* g_SysCurrentThread;"),
    (0x80143D48, 2 * 0x90, "g_GfxBuffers", "GfxFrame g_GfxBuffers[2];"),
    (0x80143E68, 0x04, "g_GfxCurrentBuffer", "GfxFrame* g_GfxCurrentBuffer;"),
    (0x80143F48, 0x80, "g_ScrollActor", "ScrollActor g_ScrollActor;"),
    (0x80143FC8, 20 * 0x74, "g_SpawnedActors", "SpawnedActor g_SpawnedActors[ACTOR_SLOT_COUNT];"),
    (0x8014598C, 0x04, "g_GfxPrimCursor", "u8* g_GfxPrimCursor;"),
    (0x801459D0, 8 * 0x04, "g_GfxOTHeads", "u32* g_GfxOTHeads[GFX_LAYER_COUNT];"),
    (0x801459F4, 0x04, "g_SceneActorDefs", "struct AreaActorDef* g_SceneActorDefs;"),
    (0x801459F8, 0x04, "g_SysSectorBuffer", "void* g_SysSectorBuffer;"),
    (0x801459FC, 0x04, "g_GfxUploadCursor", "u8* g_GfxUploadCursor;"),
    (0x80145BD4, 16 * 0x0C, "g_PaletteFades", "PaletteFade g_PaletteFades[PALETTE_FADE_COUNT];"),
    (
        0x80145D94,
        8 * 0x10,
        "g_PaletteAnimations",
        "GraphicsPaletteAnimation g_PaletteAnimations[8];",
    ),
    (0x80145E90, 0x41C, "g_Game", "GameState g_Game;"),
    (0x801462E0, 0x0FC, "g_Battle", "BattleState g_Battle;"),
    (0x80146848, 0x04, "g_EmiHeaderEntryCount", "u32* g_EmiHeaderEntryCount;"),
    (0x8014686C, 0x04, "g_SceneFlags", "u32* g_SceneFlags;"),
    (0x80146884, 0x04, "g_CurrentActor", "Actor* g_CurrentActor;"),
    (0x80146888, 34 * 0x98, "g_ActorPool", "ActorPool g_ActorPool;"),
    (0x80147CFC, 108 * 0x0C, "D_80147CFC", "PanelSortItem D_80147CFC[108];"),
    (0x80148208, 0x04, "g_ScriptActor", "Actor* g_ScriptActor;"),
    (0x80148210, 0x04, "g_ScriptState", "ScriptState* g_ScriptState;"),
    (0x80148214, 30 * 0x04, "g_AreaDrawActors", "Actor* g_AreaDrawActors[30];"),
    (0x8014828C, 40 * 0x04, "g_AreaGridActors", "sptr g_AreaGridActors[40];"),
    (0x80148330, 22 * 0x24, "g_UIPanelTasks", "MenuPanelTask g_UIPanelTasks[MENU_PANEL_COUNT];"),
    (0x80148648, 0x04, "g_UIPanelCurrent", "MenuPanelTask* g_UIPanelCurrent;"),
    (0x80148A50, 1376, "D_80148A50", "u8 D_80148A50[SND_SEQ_STATE_SIZE];"),
    (0x801490A0, 0x30, "g_UIMessageState", "MessageState g_UIMessageState;"),
    (0x8014931C, 0x0C, "g_AreaMap", "AreaMap g_AreaMap;"),
    (0x8018E268, 1376, "D_8018E268", "u8 D_8018E268[SND_SEQ_STATE_SIZE];"),
    # Battle overlay shared BSS globals
    (0x801EB4D8, 0x04, "g_BattleActorTurn", "BattleTurn* g_BattleActorTurn;"),
    (0x801EB4DC, 0x04, "D_801EB4DC", "void* D_801EB4DC;"),
    (0x801EB4E0, 0x04, "g_BattleEffectBattler", "PartyMember* g_BattleEffectBattler;"),
    (0x801EB4E8, 0x04, "g_BattleCurrentEnemy", "EnemyBattler* g_BattleCurrentEnemy;"),
    (0x801EB500, 16 * 0x118, "g_BattleEnemyBattlers", "EnemyBattler g_BattleEnemyBattlers[16];"),
    (0x801EC2E0, 0x04, "D_801EC2E0", "BattleEffect* D_801EC2E0;"),
    (0x801EC330, 32 * 0x78, "g_BattleEffects", "BattleEffect g_BattleEffects[32];"),
]

# Exact 64-bit sub-field alias mapping inside grown structs using C offsetof() expressions.
# Maps PS1 address -> (base_symbol, c_offset_expr)
GROWN_SUBFIELD_MAP: dict[int, tuple[str, str]] = {
    # AreaCellPacketList[6]
    0x80142CC0: ("g_AreaCellPacketLists", "0"),
    0x80142CC4: ("g_AreaCellPacketLists", "offsetof(AreaCellPacketList, tail)"),
    # Thread[4]
    0x80143B90: ("g_SysThreads", "offsetof(Thread, tail) + 0x08"),
    0x80143B92: ("g_SysThreads", "offsetof(Thread, tail) + 0x0A"),
    0x80143BB0: ("g_SysThreads", "offsetof(Thread, tail) + 0x28"),
    0x80143BB1: ("g_SysThreads", "offsetof(Thread, tail) + 0x29"),
    0x80143C10: ("g_SysThreads", "sizeof(Thread) + offsetof(Thread, tail) + 0x08"),
    0x80143C12: ("g_SysThreads", "sizeof(Thread) + offsetof(Thread, tail) + 0x0A"),
    0x80143C20: ("g_SysThreads", "sizeof(Thread) + offsetof(Thread, tail) + 0x18"),
    0x80143C22: ("g_SysThreads", "sizeof(Thread) + offsetof(Thread, tail) + 0x1A"),
    0x80143C24: ("g_SysThreads", "sizeof(Thread) + offsetof(Thread, tail) + 0x1C"),
    0x80143C26: ("g_SysThreads", "sizeof(Thread) + offsetof(Thread, tail) + 0x1E"),
    0x80143C28: ("g_SysThreads", "sizeof(Thread) + offsetof(Thread, tail) + 0x20"),
    0x80143C30: ("g_SysThreads", "sizeof(Thread) + offsetof(Thread, tail) + 0x28"),
    0x80143C31: ("g_SysThreads", "sizeof(Thread) + offsetof(Thread, tail) + 0x29"),
    0x80143C32: ("g_SysThreads", "sizeof(Thread) + offsetof(Thread, tail) + 0x2A"),
    0x80143C33: ("g_SysThreads", "sizeof(Thread) + offsetof(Thread, tail) + 0x2B"),
    0x80143C40: ("g_SysThreads", "2 * sizeof(Thread)"),
    0x80143C90: ("g_SysThreads", "2 * sizeof(Thread) + offsetof(Thread, tail) + 0x08"),
    # ScrollActor (g_ScrollActor at 0x80143F48; prefix < 0x4C handled in _resolve_bss_target)
    0x80143FBC: ("g_ScrollActor", "offsetof(ScrollActor, script_state)"),
    0x80143FBD: ("g_ScrollActor", "offsetof(ScrollActor, script_state) + 1"),
    0x80143FBE: ("g_ScrollActor", "offsetof(ScrollActor, script_state) + 2"),
    0x80143FBF: ("g_ScrollActor", "offsetof(ScrollActor, script_state) + 3"),
    0x80143FC0: ("g_ScrollActor", "offsetof(ScrollActor, script_state) + 4"),
    0x80143FC1: ("g_ScrollActor", "offsetof(ScrollActor, script_state) + 5"),
    0x80143FC2: ("g_ScrollActor", "offsetof(ScrollActor, script_state) + 6"),
    0x80143FC3: ("g_ScrollActor", "offsetof(ScrollActor, script_state) + 7"),
    0x80143FC4: ("g_ScrollActor", "offsetof(ScrollActor, script_state) + 8"),
    0x80143FC6: ("g_ScrollActor", "offsetof(ScrollActor, script_state) + 0x0A"),
    # GfxOTHeads[8] (0x801459D0..0x801459EF)
    0x801459D0: ("g_GfxOTHeads", "0"),
    0x801459E8: ("g_GfxOTHeads", "6 * sizeof(u32*)"),
    # GameState (g_Game at 0x80145E90)
    0x80145E90: ("g_Game", "0"),
    0x80145E91: ("g_Game", "1"),
    0x80145E92: ("g_Game", "2"),
    0x80145E93: ("g_Game", "3"),
    0x80145E94: ("g_Game", "4"),
    0x80145E98: ("g_Game", "8"),
    0x80145E9B: ("g_Game", "0x0B"),
    0x80145EC4: ("g_Game", "offsetof(PartyMember, pos.x)"),
    0x80145EC8: ("g_Game", "offsetof(PartyMember, pos.y)"),
    0x80145F00: ("g_Game", "offsetof(PartyMember, speed)"),
    0x80145F04: ("g_Game", "offsetof(PartyMember, chr)"),
    0x80145FAC: ("g_Game", "offsetof(PartyMember, u) + 0x04"),
    0x80145FB8: ("g_Game", "offsetof(PartyMember, u.field.pad_10)"),
    0x80145FBC: ("g_Game", "offsetof(PartyMember, status)"),
    0x80145FDB: ("g_Game", "sizeof(PartyMember) + 0x0B"),
    0x8014611B: ("g_Game", "2 * sizeof(PartyMember) + 0x0B"),
    0x80146250: ("g_Game", "offsetof(GameState, current)"),
    0x80146254: ("g_Game", "offsetof(GameState, party_size)"),
    0x80146255: ("g_Game", "offsetof(GameState, battle_order)"),
    0x80146256: ("g_Game", "offsetof(GameState, battle_order) + 1"),
    0x80146258: ("g_Game", "offsetof(GameState, flags)"),
    0x8014625A: ("g_Game", "offsetof(GameState, walk_flags)"),
    0x8014625C: ("g_Game", "offsetof(GameState, input)"),
    0x80146260: ("g_Game", "offsetof(GameState, gather)"),
    0x80146261: ("g_Game", "offsetof(GameState, gather) + 1"),
    0x80146262: ("g_Game", "offsetof(GameState, gather) + 2"),
    0x80146264: ("g_Game", "offsetof(GameState, gather) + 4"),
    0x80146266: ("g_Game", "offsetof(GameState, gather) + 6"),
    0x80146268: ("g_Game", "offsetof(GameState, gather) + 8"),
    0x8014626A: ("g_Game", "offsetof(GameState, gather) + 0x0A"),
    0x8014626C: ("g_Game", "offsetof(GameState, gather) + 0x0C"),
    0x8014626D: ("g_Game", "offsetof(GameState, gather) + 0x0D"),
    0x8014626E: ("g_Game", "offsetof(GameState, gather) + 0x0E"),
    0x8014626F: ("g_Game", "offsetof(GameState, gather) + 0x0F"),
    0x80146270: ("g_Game", "offsetof(GameState, gather) + 0x10"),
    0x801462AA: ("g_Game", "offsetof(GameState, base_z) + 2"),
    # BattleState (g_Battle at 0x801462E0)
    0x8014637C: ("g_Battle", "offsetof(BattleState, active_actor)"),
    0x80146380: ("g_Battle", "offsetof(BattleState, action)"),
    0x80146384: ("g_Battle", "offsetof(BattleState, target_selector)"),
    0x8014638C: ("g_Battle", "offsetof(BattleState, selected_actor)"),
    0x80146394: ("g_Battle", "offsetof(BattleState, target)"),
    0x801463A0: ("g_Battle", "offsetof(BattleState, target_record)"),
    0x801463A4: ("g_Battle", "offsetof(BattleState, choose_ending_hook)"),
    0x801463A8: ("g_Battle", "offsetof(BattleState, end_hook)"),
    0x801463AC: ("g_Battle", "offsetof(BattleState, boss_event_hook)"),
    0x801463C0: ("g_Battle", "offsetof(BattleState, action_id)"),
    0x801463C4: ("g_Battle", "offsetof(BattleState, genes)"),
    0x801463C7: ("g_Battle", "offsetof(BattleState, gene_count)"),
    0x801463C9: ("g_Battle", "offsetof(BattleState, dragon_form)"),
    0x801463CE: ("g_Battle", "offsetof(BattleState, action_lock)"),
    0x801463D8: ("g_Battle", "offsetof(BattleState, pending_status)"),
    # ActorPool (g_ActorPool at 0x80146888)
    0x80146888: ("g_ActorPool", "0"),
    0x801468C0: ("g_ActorPool", "offsetof(Actor, pos.y)"),
    0x801468E4: ("g_ActorPool", "offsetof(Actor, tint)"),
    0x80146900: ("g_ActorPool", "offsetof(Actor, move_mode)"),
    0x80146904: ("g_ActorPool", "offsetof(Actor, message_id)"),
    0x80146908: ("g_ActorPool", "offsetof(Actor, walk_dest_x)"),
    0x8014690C: ("g_ActorPool", "offsetof(Actor, walk_dest_y)"),
    0x80146910: ("g_ActorPool", "offsetof(Actor, best_dist_sq)"),
    0x80146914: ("g_ActorPool", "offsetof(Actor, ext)"),
    0x80146918: ("g_ActorPool", "offsetof(Actor, ext) + 4"),
    0x8014691C: ("g_ActorPool", "offsetof(Actor, action_index)"),
    0x80147A58: ("g_ActorPool", "offsetof(ActorPool, split.party)"),
    0x80147A8C: ("g_ActorPool", "offsetof(ActorPool, split.party) + offsetof(Actor, pos.x)"),
    0x80147A90: ("g_ActorPool", "offsetof(ActorPool, split.party) + offsetof(Actor, pos.y)"),
    # PanelSortItem[108] (D_80147CFC at 0x80147CFC)
    0x80147D08: ("D_80147CFC", "sizeof(PanelSortItem)"),
    0x80147D0C: ("D_80147CFC", "sizeof(PanelSortItem) + offsetof(PanelSortItem, z)"),
    # MenuPanelTask[22]
    0x80148334: ("g_UIPanelTasks", "0x04"),
    0x8014833A: ("g_UIPanelTasks", "0x0A"),
    0x801483C3: ("g_UIPanelTasks", "4 * sizeof(MenuPanelTask) + 0x03"),
    # MessageState (g_UIMessageState at 0x801490A0)
    0x801490AC: ("g_UIMessageState", "offsetof(MessageState, entry)"),
    0x801490B0: ("g_UIMessageState", "offsetof(MessageState, cursor)"),
    0x801490B8: ("g_UIMessageState", "offsetof(MessageState, phase)"),
    0x801490B9: ("g_UIMessageState", "offsetof(MessageState, index)"),
    0x801490BA: ("g_UIMessageState", "offsetof(MessageState, index) + 1"),
    0x801490BB: ("g_UIMessageState", "offsetof(MessageState, index) + 2"),
    0x801490BC: ("g_UIMessageState", "offsetof(MessageState, window)"),
    0x801490C7: ("g_UIMessageState", "offsetof(MessageState, window.selection_index)"),
    0x801490C8: ("g_UIMessageState", "offsetof(MessageState, window.cue_counter)"),
    0x801490CA: ("g_UIMessageState", "offsetof(MessageState, window.cue_timer)"),
    0x801490CE: ("g_UIMessageState", "offsetof(MessageState, panel_placement)"),
    0x801490CF: ("g_UIMessageState", "offsetof(MessageState, panel_placement) + 1"),
    # AreaMap (g_AreaMap at 0x8014931C)
    0x8014931C: ("g_AreaMap", "0"),
    0x80149320: ("g_AreaMap", "offsetof(AreaMap, tile_origin_x)"),
    0x80149322: ("g_AreaMap", "offsetof(AreaMap, tile_origin_y)"),
    0x80149324: ("g_AreaMap", "offsetof(AreaMap, grid_column)"),
    0x80149326: ("g_AreaMap", "offsetof(AreaMap, grid_row)"),
}


def write_if_changed(path: Path, text: str) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    if not path.exists() or path.read_text() != text:
        path.write_text(text)


def overlay_prefix(image: str) -> str:
    return "ov_" + image.removeprefix("emi/").replace("/", "_") + "__"


def _read_with_inc_c(path: Path, decomp_src: Path, seen: set[Path]) -> str:
    if path in seen or not path.is_file():
        return ""
    seen.add(path)
    txt = path.read_text(errors="replace")
    parts = [txt]
    for m in INC_C_RE.finditer(txt):
        rel = m.group(1)
        cand = path.parent / rel
        if not cand.is_file():
            cand = decomp_src / rel
        if cand.is_file():
            parts.append(_read_with_inc_c(cand, decomp_src, seen))
    return "\n".join(parts)


def _scan_tu_c_vars(txt: str) -> tuple[set[str], set[str]]:
    ext_vars: set[str] = set()
    static_vars: set[str] = set()
    for rx in (VAR_DEF_RE, FN_PTR_VAR_RE):
        for m in rx.finditer(txt):
            head, name = m.group(1), m.group(2)
            prefix_part = head[: head.rfind(name)]
            if _NON_DEF_VAR_RE.search(prefix_part):
                continue
            if re.search(r"\bstatic\b", prefix_part):
                static_vars.add(name)
            else:
                ext_vars.add(name)
    return ext_vars, static_vars


def _scan_tu_mutable_vars(txt: str) -> set[str]:
    mutable: set[str] = set()
    for rx in (VAR_DEF_RE, FN_PTR_VAR_RE):
        for m in rx.finditer(txt):
            head, name = m.group(1), m.group(2)
            prefix_part = head[: head.rfind(name)]
            if _NON_DEF_VAR_RE.search(prefix_part):
                continue
            if re.search(r"\bconst\b|PORT\s*\(\s*const\s*\)", prefix_part):
                continue
            if name.startswith(("jtbl_", "s_gap_")) or re.search(r"\bAreaLoad\b", prefix_part):
                continue
            mutable.add(name)
    return mutable


def _scan_image_c_hints(
    files: list[Path],
    sdk: set[str],
    decomp_src: Path | None = None,
    collect_bodies: bool = False,
) -> tuple[set[str], set[str], set[str], set[str]]:
    static_fns: set[str] = set()
    undefs: set[str] = set()
    fn_bodies: set[str] = set()
    ext_vars: set[str] = set()
    src_root = decomp_src or (files[0].parent if files else Path("."))
    for f in files:
        raw = _read_with_inc_c(f, src_root, set())
        for m in UNDEF_RE.finditer(raw):
            undefs.add(m.group(1))
        txt = COMMENT_RE.sub(" ", raw)
        for m in STATIC_FN_RE.finditer(txt):
            static_fns.add(m.group(1))
        if collect_bodies:
            for m in FN_BODY_RE.finditer(txt):
                fn_bodies.add(m.group(1))
        tu_ext_vars, _ = _scan_tu_c_vars(txt)
        ext_vars |= tu_ext_vars - sdk
    return static_fns, undefs, fn_bodies, ext_vars


def _collect_resident_defs(
    img_dir: Path,
    resident_images: list[str] | set[str],
    res_files: list[Path],
    sdk: set[str],
    decomp_src: Path | None = None,
) -> tuple[set[str], set[str]]:
    res_statics, _, res_bodies, res_vars = _scan_image_c_hints(
        res_files, sdk, decomp_src, collect_bodies=True
    )
    m_funcs: set[str] = set()
    for im in resident_images:
        h = image_headers.load(img_dir, im)
        m_funcs |= {n for _, _, n in h.funcs if n not in sdk}
    res_funcs = ((m_funcs - res_statics) & res_bodies) | PORT_RESIDENT_FUNCS
    return res_funcs, res_vars - res_funcs


def _write_overlay_prefix_header(img: str, info: dict, sub_aliases: set[str] | None = None) -> None:
    pref = info["prefix"]
    base_defs = set(info.get("funcs", [])) | set(info.get("vars", []))
    lines = [f"/* Generated by tools/gen.py for {img}; never edit. */"]
    for name in sorted(base_defs):
        lines.append(f"#define {name} {pref}{name}")
    for name in sorted((sub_aliases or set()) - base_defs):
        lines.append(f"#ifndef {name}")
        lines.append(f"#define {name} {pref}{name}")
        lines.append("#endif")
    write_if_changed(Path(info["header"]), "\n".join(lines) + "\n")


def write_overlay_prefix_headers(
    units: list[dict],
    resident_images: set[str],
    gen_dir: Path,
    sdk: set[str],
    decomp_src: Path | None = None,
    write_files: bool = True,
) -> dict[str, dict]:
    img_dir = gen_dir / "images"
    ov_files: dict[str, list[Path]] = defaultdict(list)
    res_files: list[Path] = []
    for u in units:
        img = u["image"]
        if img in resident_images:
            res_files.append(Path(u["file"]))
        elif img != "exe/logo":
            ov_files[img].append(Path(u["file"]))

    raw_defs: dict[str, tuple[set[str], set[str], set[str]]] = {}
    var_owners: dict[str, list[str]] = defaultdict(list)
    for img, files in sorted(ov_files.items()):
        h = image_headers.load(img_dir, img)
        static_fns, undefs, _, ext_vars = _scan_image_c_hints(files, sdk, decomp_src)
        funcs = {n for _, _, n in h.funcs if n not in sdk} - static_fns
        vars_ = ext_vars - funcs
        raw_defs[img] = (funcs, vars_, undefs)
        for v in vars_:
            var_owners[v].append(img)

    res_funcs, res_vars = _collect_resident_defs(
        img_dir, resident_images, res_files, sdk, decomp_src
    )
    res_all = res_funcs | res_vars | {c for _, _, c, _ in GROWN_GLOBALS}

    unprefixed_vars = {
        v
        for v, owners in var_owners.items()
        if len(owners) == 1
        and v not in res_all
        and v != "g_AreaLoad"
        and (not D_ADDR_RE.match(v) or owners[0] == "emi/battle/battle/03")
    }

    meta: dict[str, dict] = {}
    prefix_dir = gen_dir / "ov_prefixes"
    prefix_dir.mkdir(parents=True, exist_ok=True)

    for img in sorted(ov_files):
        pref = overlay_prefix(img)
        ov_name = pref.removesuffix("__")
        funcs, vars_, undefs = raw_defs[img]
        unpref_funcs = funcs & undefs
        pref_funcs = funcs - unpref_funcs
        prefixed_vars = vars_ - unprefixed_vars
        hdr = prefix_dir / f"{ov_name}.h"
        meta[img] = {
            "prefix": pref,
            "header": hdr.as_posix(),
            "funcs": sorted(pref_funcs),
            "unprefixed_funcs": sorted(unpref_funcs),
            "vars": sorted(prefixed_vars),
            "unprefixed_vars": sorted(vars_ & unprefixed_vars),
        }
        if write_files:
            _write_overlay_prefix_header(img, meta[img])
    return meta


_AREA_IMG_RE = re.compile(r"^emi/world\d+/area(\d+)/")
_SCENA_IMG_RE = re.compile(r"^emi/scenario/scena(\d{2})/00$")
_PTR_TABLE_TYPE_RE = re.compile(r"\b\w*Callback\b|\bScenarioCallbacks\b|\*\s*$")


def _scan_area_load_slots(decomp: Path, gen_dir: Path | None = None) -> dict[int, tuple[str, int]]:
    """Parse g_AreaLoads[area_id] -> (D_xxxxxxxx, addr) from actor_owner_run_data_2.c."""
    path = _resident_table_path(decomp, "src/engine/slus/actor_owner_run_data_2.c", gen_dir)
    if not path.is_file():
        return {}
    txt = COMMENT_RE.sub(" ", path.read_text(errors="replace"))
    m = re.search(r"\bg_AreaLoads\[[^\]]+\]\s*=\s*\{(.*?)\};", txt, re.S)
    if not m:
        return {}
    out: dict[int, tuple[str, int]] = {}
    for aid, entry in enumerate(x.strip() for x in m.group(1).split(",") if x.strip()):
        dm = re.search(r"\bD_(801[CEFD][0-9A-F]{4})\b", entry)
        if dm:
            addr = int(dm.group(1), 16)
            if addr >= 0x801CE400:
                out[aid] = (f"D_{dm.group(1)}", addr)
    return out


def _scan_area_id_constants(decomp: Path) -> dict[str, int]:
    """Parse AREA_ID_* enum constants from include/area/map.h."""
    path = decomp / "include/area/map.h"
    if not path.is_file():
        return {}
    txt = COMMENT_RE.sub(" ", path.read_text(errors="replace"))
    return {
        m.group(1): int(m.group(2), 0)
        for m in re.finditer(r"\b(AREA_ID_\w+)\s*=\s*(0x[0-9A-Fa-f]+|\d+)\b", txt)
    }


def _scan_world_map_region_slots(
    decomp: Path, gen_dir: Path | None = None
) -> dict[int, tuple[str, int]]:
    """Parse g_WorldMapRegions[...] area_id -> (D_xxxxxxxx, addr) map_points slots."""
    path = _resident_table_path(decomp, "src/engine/game/00/data.c", gen_dir)
    if not path.is_file():
        return {}
    txt = COMMENT_RE.sub(" ", path.read_text(errors="replace"))
    m = re.search(r"\bg_WorldMapRegions\[[^\]]+\]\s*=\s*\{(.*?)\};", txt, re.S)
    if not m:
        return {}
    area_ids = _scan_area_id_constants(decomp)
    out: dict[int, tuple[str, int]] = {}
    for row in re.findall(r"\{[^{}]*\{[^{}]*\}[^{}]*\}", m.group(1)):
        dm = re.search(r"&\s*D_(801[CEFD][0-9A-F]{4})\b", row)
        am = re.search(r",\s*(AREA_ID_\w+|\d+)\s*,\s*\{", row)
        if not dm or not am:
            continue
        aid_tok = am.group(1)
        aid = int(aid_tok, 0) if aid_tok.isdigit() else area_ids.get(aid_tok)
        addr = int(dm.group(1), 16)
        if aid is not None and addr >= 0x801CE400:
            out[aid] = (f"D_{dm.group(1)}", addr)
    return out


def _scan_scenario_table_slots(
    decomp: Path, gen_dir: Path | None = None
) -> dict[int, list[tuple[str, int]]]:
    """Parse D_801CD4C0[20] and D_801CD510[20] per-scenario window slots from game/00/data.c."""
    path = _resident_table_path(decomp, "src/engine/game/00/data.c", gen_dir)
    if not path.is_file():
        return {}
    txt = COMMENT_RE.sub(" ", path.read_text(errors="replace"))
    out: dict[int, list[tuple[str, int]]] = defaultdict(list)
    seen: dict[int, set[str]] = defaultdict(set)
    for tbl in ("D_801CD4C0", "D_801CD510", "g_ScenarioHandlers"):
        m = re.search(rf"\b{tbl}\[[^\]]+\]\s*=\s*\{{(.*?)\}};", txt, re.S)
        if not m:
            continue
        for sid, entry in enumerate(x.strip() for x in m.group(1).split(",") if x.strip()):
            dm = re.search(r"\bD_(801[CEFD][0-9A-F]{4})\b", entry)
            if not dm:
                continue
            sym = f"D_{dm.group(1)}"
            addr = int(dm.group(1), 16)
            if addr >= 0x801CE400 and sym not in seen[sid]:
                seen[sid].add(sym)
                out[sid].append((sym, addr))
    return out


def _is_pointer_table_decl(raw_no_comments: str, var_name: str) -> bool:
    """Return True when var_name is declared as a pointer-array / callback-table at file scope."""
    for m in FN_PTR_VAR_RE.finditer(raw_no_comments):
        if m.group(2) == var_name:
            return True
    for m in VAR_DEF_RE.finditer(raw_no_comments):
        if m.group(2) != var_name:
            continue
        head = m.group(1)
        prefix = head[: head.rfind(var_name)].strip()
        if _PTR_TABLE_TYPE_RE.search(prefix):
            return True
    return False


def _collect_scena_interior_targets(
    img: str,
    h: image_headers.ImageHeader,
    func_names: set[str],
    exact_addrs: set[int],
    scena_table_slots: dict[int, list[tuple[str, int]]],
    sdk: set[str],
) -> list[tuple[str, str, int]]:
    sm = _SCENA_IMG_RE.match(img)
    if not sm:
        return []
    sid = int(sm.group(1))
    sorted_data = [
        (a, n)
        for a, n in sorted(h.data)
        if not n.startswith("jtbl_") and n not in func_names and n not in sdk
    ]
    out: list[tuple[str, str, int]] = []
    for slot_sym, slot_addr in scena_table_slots.get(sid, []):
        if slot_addr in exact_addrs:
            continue
        prev = [(a, n) for a, n in sorted_data if a < slot_addr]
        if not prev:
            continue
        pa, pn = prev[-1]
        diff = slot_addr - pa
        if diff > 0 and (diff % 4) == 0:
            out.append((slot_sym, pn, diff // 4))
    return out


def _collect_overlay_wrapper_targets(
    img_dir: Path,
    ov_meta: dict[str, dict],
    sdk: set[str],
    decomp: Path | None,
    gen_dir: Path | None = None,
) -> tuple[
    dict[str, set[str]],
    dict[str, list[tuple[str, str]]],
    dict[str, tuple[str, int]],
    dict[str, list[tuple[str, str, int]]],
    dict[str, list[tuple[str, int]]],
]:
    window_slot_syms = _scan_window_slot_syms(decomp, gen_dir) if decomp is not None else {}
    addr_to_win_slot = {addr: sym for sym, addr in window_slot_syms.items()}
    area_load_slots = _scan_area_load_slots(decomp, gen_dir) if decomp is not None else {}
    scena_table_slots = _scan_scenario_table_slots(decomp, gen_dir) if decomp is not None else {}

    wanted_by_img: dict[str, set[str]] = {}
    exact_data_by_img: dict[str, list[tuple[str, str]]] = {}
    area_slot_by_img: dict[str, tuple[str, int]] = {}
    scena_interior_by_img: dict[str, list[tuple[str, str, int]]] = {}
    scena_slots_by_img: dict[str, list[tuple[str, int]]] = {}
    for img, info in ov_meta.items():
        h = image_headers.load(img_dir, img)
        ext = set(info["funcs"]) | set(info.get("unprefixed_funcs", []))
        func_names = {n for _, _, n in h.funcs}
        wanted_by_img[img] = {n for _, _, n in h.funcs if n not in ext and n not in sdk}
        am = _AREA_IMG_RE.match(img)
        sm = _SCENA_IMG_RE.match(img)
        own_addrs: set[int] | None = None
        if am:
            aid = int(am.group(1))
            if h.load == _AREA_LOAD_BASE and aid in area_load_slots:
                area_slot_by_img[img] = area_load_slots[aid]
                own_addrs = {area_load_slots[aid][1]}
            else:
                own_addrs = set()
        elif sm:
            sid = int(sm.group(1))
            sc_slots = scena_table_slots.get(sid, [])
            if sc_slots:
                scena_slots_by_img[img] = sc_slots

        exact_list = [
            (addr_to_win_slot[a], n)
            for a, n in sorted(h.data)
            if a in addr_to_win_slot
            and (own_addrs is None or a in own_addrs)
            and not n.startswith("jtbl_")
            and n not in func_names
            and n not in sdk
        ]
        exact_data_by_img[img] = exact_list
        exact_addrs = {
            a
            for a, n in h.data
            if a in addr_to_win_slot
            and (own_addrs is None or a in own_addrs)
            and n not in func_names
        }

        interior = _collect_scena_interior_targets(
            img, h, func_names, exact_addrs, scena_table_slots, sdk
        )
        if interior:
            scena_interior_by_img[img] = interior

        info["static_fn_slots"] = {}
        info["window_bindings"] = []
        info["mutable_regions"] = []
    return (
        wanted_by_img,
        exact_data_by_img,
        area_slot_by_img,
        scena_interior_by_img,
        scena_slots_by_img,
    )


def _find_tu_static_funcs(txt: str, wanted: set[str], exported: set[str]) -> list[str]:
    if not wanted:
        return []
    found: list[str] = []
    seen: set[str] = set()
    for m in FN_BODY_RE.finditer(txt):
        name = m.group(1)
        if name in wanted and name not in exported and name not in seen:
            seen.add(name)
            found.append(name)
    return found


def _find_tu_window_bindings(
    txt: str,
    exact_targets: list[tuple[str, str]],
    area_target: tuple[str, int] | None,
    scena_targets: list[tuple[str, str, int]],
    bound: set[str],
    scena_slots: list[tuple[str, int]] = (),
) -> list[tuple[str, str, int]]:
    if not exact_targets and area_target is None and not scena_targets and not scena_slots:
        return []
    ext_vars, static_vars = _scan_tu_c_vars(txt)
    defined_vars = ext_vars | static_vars
    bindings: list[tuple[str, str, int]] = []
    for slot_sym, var_name in exact_targets:
        if var_name in defined_vars and slot_sym not in bound:
            bound.add(slot_sym)
            bindings.append((slot_sym, var_name, 0))
    if area_target is not None and area_target[0] not in bound:
        slot_sym = area_target[0]
        al_match = _AREA_LOAD_DEF_RE.search(txt)
        if al_match and al_match.group(2) in defined_vars:
            bound.add(slot_sym)
            bindings.append((slot_sym, al_match.group(2), 0))
    for slot_sym, parent_name, ptr_idx in scena_targets:
        if (
            slot_sym not in bound
            and parent_name in defined_vars
            and _is_pointer_table_decl(txt, parent_name)
        ):
            bound.add(slot_sym)
            bindings.append((slot_sym, parent_name, ptr_idx))
    if scena_slots:
        tu_ptr_tables = sorted(
            (int(dm.group(1), 16), vn)
            for vn in defined_vars
            if (dm := D_ADDR_RE.match(vn)) and _is_pointer_table_decl(txt, vn)
        )
        for slot_sym, slot_addr in scena_slots:
            if slot_sym in bound:
                continue
            prev = [(pa, pn) for pa, pn in tu_ptr_tables if pa <= slot_addr]
            if not prev:
                continue
            pa, pn = prev[-1]
            diff = slot_addr - pa
            if 0 <= diff <= 0x100 and (diff % 4) == 0:
                bound.add(slot_sym)
                bindings.append((slot_sym, pn, diff // 4))
    return bindings


def _emit_static_wrapper_file(
    wrap_path: Path,
    src_path: Path,
    pref: str,
    found_static: list[str],
    found_bindings: list[tuple[str, str, int]],
    meta_entry: dict,
    exported: set[str],
    expr_bindings: list[tuple[str, int, str, str]] = (),
    found_mutable: list[str] = (),
    tu_idx: int = 0,
) -> None:
    lines: list[str] = []
    if found_bindings or expr_bindings or found_mutable:
        lines.append("#include <stddef.h>")
    lines.append(f'#include "{src_path.as_posix()}"')
    for fn in found_static:
        slot_sym = f"{pref}slot_{fn}"
        meta_entry["static_fn_slots"][fn] = slot_sym
        exported.add(fn)
        lines.append(f"const void* const {slot_sym} = (const void*)&{fn};")
    for slot_sym, var_name, ptr_idx in found_bindings:
        dptr_sym = f"{pref}dptr_{slot_sym}"
        dsz_sym = f"{pref}dsz_{slot_sym}"
        meta_entry["window_bindings"].append([slot_sym, dptr_sym, dsz_sym])
        if ptr_idx == 0:
            lines.append(f"const void* const {dptr_sym} = (const void*)&{var_name};")
            lines.append(
                f"const size_t {dsz_sym} = sizeof({var_name}) <= 0x{WINDOW_SLOT_BYTES:X}u "
                f"? sizeof({var_name}) : 0x{WINDOW_SLOT_BYTES:X}u;"
            )
        else:
            off = f"({ptr_idx}u * sizeof(void*))"
            lines.append(
                f"const void* const {dptr_sym} = (const void*)((const char*)&{var_name} + {off});"
            )
            lines.append(
                f"const size_t {dsz_sym} = sizeof({var_name}) > {off} "
                f"? ((sizeof({var_name}) - {off}) <= 0x{WINDOW_SLOT_BYTES:X}u "
                f"? (sizeof({var_name}) - {off}) : 0x{WINDOW_SLOT_BYTES:X}u) "
                f": 0u;"
            )
    for slot_sym, _addr, ptr_expr, sz_expr in expr_bindings:
        dptr_sym = f"{pref}dptr_{slot_sym}"
        dsz_sym = f"{pref}dsz_{slot_sym}"
        meta_entry["window_bindings"].append([slot_sym, dptr_sym, dsz_sym])
        lines.append(f"const void* const {dptr_sym} = (const void*)({ptr_expr});")
        lines.append(
            f"const size_t {dsz_sym} = ({sz_expr}) <= 0x{WINDOW_SLOT_BYTES:X}u "
            f"? ({sz_expr}) : 0x{WINDOW_SLOT_BYTES:X}u;"
        )
    for var_name in found_mutable:
        mptr_sym = f"{pref}mptr_{tu_idx}_{var_name}"
        msz_sym = f"{pref}msz_{tu_idx}_{var_name}"
        meta_entry["mutable_regions"].append([mptr_sym, msz_sym])
        lines.append(f"void* const {mptr_sym} = (void*)&{var_name};")
        lines.append(f"const size_t {msz_sym} = sizeof({var_name});")
    write_if_changed(wrap_path, "\n".join(lines) + "\n")


def write_static_fn_wrappers(
    units: list[dict],
    res_set: set[str],
    gen_dir: Path,
    ov_meta: dict[str, dict],
    sdk: set[str],
    decomp_src: Path | None = None,
    decomp: Path | None = None,
) -> dict[str, str]:
    """Generate thin .c wrappers for overlay TUs exporting static functions and window data slots."""
    wrap_dir = gen_dir / "static_wrappers"
    wrap_dir.mkdir(parents=True, exist_ok=True)
    file_overrides: dict[str, str] = {}

    (
        wanted_by_img,
        exact_data_by_img,
        area_slot_by_img,
        scena_interior_by_img,
        scena_slots_by_img,
    ) = _collect_overlay_wrapper_targets(gen_dir / "images", ov_meta, sdk, decomp, gen_dir)
    exported_by_img: dict[str, set[str]] = defaultdict(set)
    bound_slots_by_img: dict[str, set[str]] = defaultdict(set)
    for idx, u in enumerate(units):
        img = u["image"]
        if img in res_set or img not in ov_meta:
            continue
        wanted = wanted_by_img.get(img, set())
        exact_targets = exact_data_by_img.get(img, [])
        area_target = area_slot_by_img.get(img)
        scena_targets = scena_interior_by_img.get(img, [])
        scena_slots = scena_slots_by_img.get(img, [])
        expr_bindings = SCENA_STATIC_TABLE_BINDINGS.get(u.get("key", ""), ())
        src_path = Path(u["file"])
        raw = _read_with_inc_c(src_path, decomp_src or src_path.parent, set())
        txt = COMMENT_RE.sub(" ", raw)
        found_mutable = sorted(
            v
            for v in _scan_tu_mutable_vars(txt)
            if not _is_pointer_table_decl(txt, v)
            and v not in sdk
            and v not in ov_meta[img].get("funcs", [])
            and v not in ov_meta[img].get("unprefixed_funcs", [])
        )
        if (
            not wanted
            and not exact_targets
            and area_target is None
            and not scena_targets
            and not scena_slots
            and not expr_bindings
            and not found_mutable
        ):
            continue
        if expr_bindings:
            ext_v, static_v = _scan_tu_c_vars(txt)
            tu_vars = ext_v | static_v
            expr_bindings = tuple(b for b in expr_bindings if any(v in b[2] for v in tu_vars))
        found_static = _find_tu_static_funcs(txt, wanted, exported_by_img[img])
        found_bindings = _find_tu_window_bindings(
            txt, exact_targets, area_target, scena_targets, bound_slots_by_img[img], scena_slots
        )
        if expr_bindings:
            expr_syms = {s for s, _, _, _ in expr_bindings}
            found_bindings = [b for b in found_bindings if b[0] not in expr_syms]
            bound_slots_by_img[img].update(expr_syms)
        if not found_static and not found_bindings and not expr_bindings and not found_mutable:
            continue
        pref = ov_meta[img]["prefix"]
        wrap_path = wrap_dir / f"{pref}{idx}_{src_path.stem}.c"
        _emit_static_wrapper_file(
            wrap_path,
            src_path,
            pref,
            found_static,
            found_bindings,
            ov_meta[img],
            exported_by_img[img],
            expr_bindings,
            found_mutable,
            idx,
        )
        file_overrides[u["file"]] = wrap_path.as_posix()

    return file_overrides


_SPLAT_END_RE = re.compile(r"^\s*-\s*\[\s*(0x[0-9a-fA-F]+|\d+)\s*\]\s*$")
_SPLAT_SEG_RE = re.compile(r"^\s{2}-\s+name:\s*(.+)$")
_SPLAT_KV_RE = re.compile(r"^\s{4}(\w+):\s*(.*)$")
_SPLAT_SUB_LIST_RE = re.compile(r"^\s{6}-\s*\[(.+)\]\s*$")
_SPLAT_SUB_DICT_RE = re.compile(r"^\s{6}-\s*\{(.+)\}\s*$")
_IDENT_RE = re.compile(r"\b[A-Za-z_][A-Za-z0-9_]*\b")
_EXTERN_DECL_RE = re.compile(r"^\s*extern\b[^;{]*;", re.M)

_PS1_PRIM_SIZES: dict[str, int] = {
    "u8": 1,
    "s8": 1,
    "char": 1,
    "unsigned char": 1,
    "signed char": 1,
    "u16": 2,
    "s16": 2,
    "short": 2,
    "unsigned short": 2,
    "u32": 4,
    "s32": 4,
    "int": 4,
    "unsigned int": 4,
    "long": 4,
    "unsigned long": 4,
    "uptr": 4,
    "sptr": 4,
    "Callback": 4,
    "EMIModuleId": 4,
    "OverlayHeader": 4,
    "BundleOpcodeCallback": 4,
    "ScriptOpCallback": 4,
    "ScriptVarOpCallback": 4,
}


def _parse_splat_sub_entry(line: str) -> tuple[int, str, str] | None:
    m_sub = _SPLAT_SUB_LIST_RE.match(line)
    if m_sub:
        parts = [p.strip() for p in m_sub.group(1).split(",")]
        return (
            int(parts[0], 0),
            parts[1] if len(parts) > 1 else "",
            parts[2] if len(parts) > 2 else "",
        )
    m_dict = _SPLAT_SUB_DICT_RE.match(line)
    if not m_dict:
        return None
    kv: dict[str, str] = {}
    for item in m_dict.group(1).split(","):
        if ":" in item:
            kk, vv = item.split(":", 1)
            kv[kk.strip()] = vv.strip()
    if "start" not in kv:
        return None
    return (
        int(kv["start"], 0),
        kv.get("linker_section_order", kv.get("type", "")),
        kv.get("name", ""),
    )


def _segments_to_vram_spans(
    segments: list[dict], end_rom: int | None
) -> list[tuple[int, int, str, str]]:
    out: list[tuple[int, int, str, str]] = []
    for i, seg in enumerate(segments):
        if seg["start"] is None or seg["vram"] is None or not seg["subsegments"]:
            continue
        seg_end_rom = next(
            (nxt["start"] for nxt in segments[i + 1 :] if nxt["start"] is not None), end_rom
        )
        if seg_end_rom is None:
            continue
        vram_delta = seg["vram"] - seg["start"]
        subs = seg["subsegments"]
        for j, (off, kind, stem) in enumerate(subs):
            next_off = subs[j + 1][0] if j + 1 < len(subs) else seg_end_rom
            out.append((off + vram_delta, next_off + vram_delta, kind, stem))
    return out


def parse_splat_subsegments(splat_path: Path) -> list[tuple[int, int, str, str]]:
    """Parse a splat.yaml file into (vram_start, vram_end, section_kind, stem) tuples."""
    if not splat_path.is_file():
        return []
    segments: list[dict] = []
    cur_seg: dict | None = None
    in_sub = False
    end_rom: int | None = None
    for raw in splat_path.read_text(errors="replace").splitlines():
        line = raw.split("#", 1)[0].rstrip()
        if not line.strip():
            continue
        m_end = _SPLAT_END_RE.match(line)
        if m_end:
            end_rom = int(m_end.group(1), 0)
            in_sub = False
            cur_seg = None
            continue
        m_seg = _SPLAT_SEG_RE.match(line)
        if m_seg:
            cur_seg = {
                "name": m_seg.group(1).strip(),
                "start": None,
                "vram": None,
                "subsegments": [],
            }
            segments.append(cur_seg)
            in_sub = False
            continue
        if cur_seg is None:
            continue
        m_kv = _SPLAT_KV_RE.match(line)
        if m_kv:
            k, v = m_kv.group(1), m_kv.group(2).strip()
            in_sub = k == "subsegments"
            if k in ("start", "vram"):
                cur_seg[k] = int(v, 0)
            continue
        if in_sub:
            entry = _parse_splat_sub_entry(line)
            if entry is not None:
                cur_seg["subsegments"].append(entry)
    return _segments_to_vram_spans(segments, end_rom)


def _estimate_ps1_decl_size(raw_no_comments: str, vname: str) -> int | None:
    """Return exact PS1 byte size when determinable from a simple C declaration, else None."""
    m = re.search(
        rf"^(?![ \t#}}])((?:static\s+|const\s+|volatile\s+)*([A-Za-z_][A-Za-z0-9_*\s]*?)\b{re.escape(vname)}\s*((?:\[[^\]]*\]\s*)*)(?:ALIGNED\s*\([^)]*\)\s*|PACKED\s*)*)(?:=|;)",
        raw_no_comments,
        re.M,
    )
    if not m:
        return None
    type_str = " ".join(m.group(2).split())
    dims_str = m.group(3)
    type_clean = re.sub(r"\b(?:static|const|volatile)\b", "", type_str).strip()
    if "*" in type_clean:
        elem_size = 4
    elif type_clean in _PS1_PRIM_SIZES:
        elem_size = _PS1_PRIM_SIZES[type_clean]
    else:
        return None
    if not dims_str.strip():
        return elem_size
    dims = re.findall(r"\[\s*([^\]]*)\s*\]", dims_str)
    count = 1
    for d in dims:
        if not d:
            return None
        try:
            count *= int(d, 0)
        except ValueError:
            return None
    return elem_size * count


def _scan_referenced_identifiers(
    units: list[dict], decomp_src: Path, port_src: Path | None = None
) -> set[str]:
    """Collect all identifier tokens referenced in compiled C units (excluding pure extern decls)."""
    refs: set[str] = set()
    for u in units:
        raw = _read_with_inc_c(Path(u["file"]), decomp_src, set())
        txt = _EXTERN_DECL_RE.sub("", COMMENT_RE.sub(" ", raw))
        refs.update(_IDENT_RE.findall(txt))
    if port_src is not None and port_src.is_dir():
        for p in port_src.rglob("*"):
            if p.suffix in (".c", ".h", ".cpp"):
                txt = COMMENT_RE.sub(" ", p.read_text(errors="replace"))
                refs.update(_IDENT_RE.findall(txt))
    return refs


def _load_manifest_or_toml_symbols(
    decomp: Path, img: str, manifest_img: dict | None
) -> tuple[dict[str, int], dict[str, int]]:
    data: dict[str, int] = {}
    sizes: dict[str, int] = {}
    if manifest_img is not None and "data" in manifest_img:
        for row in manifest_img["data"]:
            name = str(row[1])
            data[name] = int(row[0])
            if len(row) > 2 and int(row[2]) > 0:
                sizes[name] = int(row[2])
        return data, sizes
    import tomllib

    toml_path = decomp / "config/symbols" / (img.replace("/", "+") + ".toml")
    if toml_path.is_file():
        for tbl in tomllib.loads(toml_path.read_text()).values():
            if not isinstance(tbl, dict):
                continue
            for name, row in tbl.items():
                if isinstance(row, dict) and "addr" in row and row.get("type") != "func":
                    data[name] = int(row["addr"])
                    if "size" in row and int(row["size"]) > 0:
                        sizes[name] = int(row["size"])
    return data, sizes


def _load_image_toml_data(
    decomp: Path,
    img_dir: Path,
    img: str,
    files: list[Path],
    resident_images: set[str],
    slus_extra: dict[str, int],
    decomp_src: Path,
    manifest_img: dict | None = None,
) -> tuple[dict[str, int], dict[str, int], image_headers.ImageHeader]:
    toml_data, toml_sizes = _load_manifest_or_toml_symbols(decomp, img, manifest_img)
    h = image_headers.load(img_dir, img)
    for a, n in h.data:
        toml_data.setdefault(n, a)
    if img == "exe/slus_004_22":
        for n, a in slus_extra.items():
            toml_data.setdefault(n, a)
    elif img not in resident_images:
        for f in files:
            raw_f = COMMENT_RE.sub(" ", _read_with_inc_c(f, decomp_src, set()))
            for m in re.finditer(r"\bD_([0-9A-Fa-f]{8})\b", raw_f):
                toml_data.setdefault(m.group(0), int(m.group(1), 16))
    return toml_data, toml_sizes, h


def _collect_image_file_defs(
    files: list[Path],
    toml_data: dict[str, int],
    data_subs: list[tuple[int, int, str, str]],
    sdk: set[str],
    decomp_src: Path,
    extra_parents: set[str] | None = None,
) -> tuple[
    dict[Path, set[str]],
    dict[Path, set[str]],
    dict[Path, str],
    list[tuple[int, str, Path]],
    set[str],
]:
    file_defs: dict[Path, set[str]] = {}
    file_statics: dict[Path, set[str]] = {}
    file_raws: dict[Path, str] = {}
    defined_addrs: list[tuple[int, str, Path]] = []
    all_defined: set[str] = set()
    wanted_parents = extra_parents or set()
    for f in files:
        raw = COMMENT_RE.sub(" ", _read_with_inc_c(f, decomp_src, set()))
        file_raws[f] = raw
        ext_v, static_v = _scan_tu_c_vars(raw)
        vdefs = ext_v - sdk
        all_v = vdefs | static_v
        for vname in all_v:
            if vname not in toml_data:
                gm = GAP_ADDR_RE.match(vname)
                if gm:
                    toml_data[vname] = int(gm.group(1), 16)
        # Seed single-definition lifted data files (e.g. overlay_data*.c) from splat.yaml.
        if len(all_v) == 1:
            sole = next(iter(all_v))
            if sole not in toml_data:
                dm = D_ADDR_RE.match(sole)
                matching = [s for s in data_subs if s[3] == f.stem or s[3].endswith("/" + f.stem)]
                if dm:
                    toml_data[sole] = int(dm.group(1), 16)
                elif len(matching) == 1:
                    toml_data[sole] = matching[0][0]
        f_vdefs = {v for v in all_v if v in toml_data or v in wanted_parents} | vdefs
        file_defs[f] = f_vdefs
        file_statics[f] = f_vdefs - vdefs
        all_defined |= f_vdefs
        for vname in f_vdefs:
            if vname in toml_data:
                defined_addrs.append((toml_data[vname], vname, f))
    defined_addrs.sort()
    return file_defs, file_statics, file_raws, defined_addrs, all_defined


def _compute_parent_spans(
    defined_addrs: list[tuple[int, str, Path]],
    subsegments: list[tuple[int, int, str, str]],
    func_addrs: list[int],
    file_raws: dict[Path, str],
    toml_sizes: dict[str, int] | None = None,
) -> list[tuple[int, int, str, Path]]:
    """Compute strict [start, end) PS1 byte spans for every defined data variable."""
    spans: list[tuple[int, int, str, Path]] = []
    for idx, (da, dname, df) in enumerate(defined_addrs):
        sub_end: int | None = None
        for vs, ve, kind, _ in subsegments:
            if vs <= da < ve:
                if kind in (".data", ".rodata", "data"):
                    sub_end = ve
                    break
                if kind == "c":
                    nxt_fn = next((fa for fa in func_addrs if fa > da), ve)
                    sub_end = min(ve, nxt_fn)
                    break
        if sub_end is None:
            continue
        if idx + 1 < len(defined_addrs) and defined_addrs[idx + 1][0] > da:
            sub_end = min(sub_end, defined_addrs[idx + 1][0])
        decl_size = _estimate_ps1_decl_size(file_raws[df], dname)
        if decl_size is not None:
            sub_end = min(sub_end, da + decl_size)
        if toml_sizes is not None:
            toml_size = toml_sizes.get(dname, 0)
            if toml_size > 0:
                sub_end = min(sub_end, da + toml_size)
        if sub_end > da:
            spans.append((da, sub_end, dname, df))
    return spans


def _format_alias_asm(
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


def _resolve_alias_parent(
    parent_name: str,
    is_resident: bool,
    ov_pref: str,
    ov_pref_vars: set[str],
    ov_unpref: set[str],
    df_defs: set[str],
) -> tuple[str, bool] | None:
    if is_resident:
        return (parent_name, False)
    if parent_name in ov_pref_vars:
        return (ov_pref + parent_name, False)
    if parent_name in ov_unpref:
        return (parent_name, False)
    if parent_name in df_defs:
        return (parent_name, True)
    return None


def _emit_file_sub_alias_wrapper(
    img: str,
    df: Path,
    include_target: str,
    aliases: list[tuple[str, str, int, int, int | None]],
    is_resident: bool,
    ov_pref_vars: set[str],
    ov_unpref: set[str],
    df_defs: set[str],
    df_statics: set[str],
    emitted_resident_syms: set[str],
    emitted_ov_syms: set[tuple[str, str]],
    emitted_global_syms: set[str],
    ov_unpref_sub_syms: set[str],
    prefixed_sub_syms: set[str],
    emitted_meta: dict[str, dict],
    alias_dir: Path,
    sym_prefix: str,
    file_idx: int,
    df_raw: str = "",
) -> str | None:
    ov_pref = "" if is_resident else overlay_prefix(img)
    lines = [
        f"/* Generated by tools/gen.py; never edit. Sub-field aliases for {df.name}. */",
        f'#include "{include_target}"',
    ]
    emitted_any = False
    kept_statics: set[str] = set()
    p = sym_prefix
    for sym, parent_name, off, span_size, emit_off_override in aliases:
        resolved = _resolve_alias_parent(
            parent_name, is_resident, ov_pref, ov_pref_vars, ov_unpref, df_defs
        )
        if resolved is None:
            continue
        actual_parent, is_local_static = resolved
        if is_resident:
            if sym in emitted_resident_syms:
                continue
            emit_sym = sym
            emitted_resident_syms.add(sym)
        else:
            if (img, sym) in emitted_ov_syms:
                continue
            emitted_ov_syms.add((img, sym))
            if sym in ov_unpref_sub_syms:
                emit_sym = sym
            else:
                emit_sym = ov_pref + sym
                prefixed_sub_syms.add(sym)
        if emit_off_override is not None:
            emit_off = emit_off_override
        elif off > 0 and off % 4 == 0 and df_raw and _is_pointer_table_decl(df_raw, parent_name):
            emit_off = off * 2
        else:
            emit_off = off
        rhs64 = f"{p}{actual_parent}" if emit_off == 0 else f"{p}{actual_parent} + 0x{emit_off:X}"
        if (is_local_static or parent_name in df_statics) and actual_parent not in kept_statics:
            kept_statics.add(actual_parent)
            lines.append(
                f"static const void* const __bof3_keep_{actual_parent}"
                f" __attribute__((used)) = (const void*)&{actual_parent};"
            )
        emitted_global_syms.add(emit_sym)
        emitted_any = True
        if emit_off != off:
            rhs32 = f"{p}{actual_parent}" if off == 0 else f"{p}{actual_parent} + 0x{off:X}"
            lines.append(
                "#if (defined(__SIZEOF_POINTER__) && __SIZEOF_POINTER__ == 8) || defined(_WIN64)"
            )
            lines.extend(_format_alias_asm(emit_sym, rhs64, emit_off, sym_prefix, is_global=True))
            lines.append("#else")
            lines.extend(_format_alias_asm(emit_sym, rhs32, off, sym_prefix, is_global=True))
            lines.append("#endif")
        else:
            lines.extend(_format_alias_asm(emit_sym, rhs64, emit_off, sym_prefix, is_global=True))
        emitted_meta[emit_sym] = {
            "image": img,
            "symbol": sym,
            "file": df.as_posix(),
            "parent": actual_parent,
            "offset": off,
            "parent_size": span_size,
            "static": is_local_static,
        }
    if not emitted_any:
        return None
    wrap = alias_dir / f"{img.replace('/', '_')}_{file_idx}_{df.stem}.c"
    write_if_changed(wrap, "\n".join(lines) + "\n")
    return wrap.as_posix()


def _match_ptr_aliases(
    ptr_aliases: list[list[int | str]],
    file_defs: dict[Path, set[str]],
    parent_spans: list[tuple[int, int, str, Path]],
    file_raws: dict[Path, str],
    toml_sizes: dict[str, int],
    skip_syms: set[str],
) -> tuple[dict[Path, list[tuple[str, str, int, int, int | None]]], set[str]]:
    """Resolve manifest ptr_aliases [[addr, sym, parent, index], ...] to defining C files."""
    per_file: dict[Path, list[tuple[str, str, int, int, int | None]]] = defaultdict(list)
    matched_syms: set[str] = set()
    if not ptr_aliases:
        return per_file, matched_syms
    owner_by_var: dict[str, Path] = {}
    for df in sorted(file_defs):
        for vname in file_defs[df]:
            owner_by_var.setdefault(vname, df)
    span_by_parent: dict[tuple[Path, str], int] = {
        (df, dname): end - da for da, end, dname, df in parent_spans
    }
    for row in sorted(ptr_aliases, key=lambda r: (int(r[0]), str(r[1]))):
        sym = str(row[1])
        parent = str(row[2])
        ptr_idx = int(row[3])
        if sym in skip_syms or sym in matched_syms or ptr_idx < 0:
            continue
        df = owner_by_var.get(parent)
        if df is None:
            continue
        ps1_off = ptr_idx * 4
        emit_off = ptr_idx * 8
        span_size = span_by_parent.get((df, parent))
        if span_size is None:
            span_size = max(
                toml_sizes.get(parent, 0),
                _estimate_ps1_decl_size(file_raws[df], parent) or 0,
                ps1_off + 4,
            )
        per_file[df].append((sym, parent, ps1_off, span_size, emit_off))
        matched_syms.add(sym)
    return per_file, matched_syms


def _match_sub_aliases(
    img: str,
    toml_data: dict[str, int],
    parent_spans: list[tuple[int, int, str, Path]],
    skip_syms: set[str],
    referenced_syms: set[str],
) -> dict[Path, list[tuple[str, str, int, int, int | None]]]:
    per_file: dict[Path, list[tuple[str, str, int, int, int | None]]] = defaultdict(list)
    for sym, addr in sorted(toml_data.items()):
        if (
            sym in skip_syms
            or sym.startswith("jtbl_")
            or FUNC_ADDR_RE.match(sym)
            or sym not in referenced_syms
        ):
            continue
        if img == "exe/slus_004_22" and addr >= 0x80183B78:
            continue
        for da, end, dname, df in parent_spans:
            if da <= addr < end:
                if img == "exe/slus_004_22" and dname == "g_AreaLoads":
                    break
                per_file[df].append((sym, dname, addr - da, end - da, None))
                break
    return per_file


def _scan_data_named_code_ptrs(decomp: Path) -> dict[str, tuple[int, str, str]]:
    out: dict[str, tuple[int, str, str]] = {}
    specs = (
        (
            "src/engine/game/00/data.c",
            r"\(\s*SceneActorCallback\s*\)\s*&\s*(D_(801[CEFD][0-9A-F]{4}))\b",
            "void",
            "void* a0, void* a1",
            0x801CE400,
        ),
        (
            "src/engine/slus/actor_owner_run_data_2.c",
            r"\(\s*CellDrawCallback\s*\)\s*&\s*(D_(801[CEFD][0-9A-F]{4}))\b",
            "void",
            "u8* a0, s32 a1, s32 a2",
            0x801CE400,
        ),
        (
            "src/engine/slus/ui_window_line_data_2.c",
            r"\(\s*Callback\s*\)\s*&\s*(D_(80[01][0-9A-F]{5}))\b",
            "void",
            "void",
            0,
        ),
    )
    for rel, pat, ret, params, min_addr in specs:
        path = decomp / rel
        if not path.is_file():
            continue
        txt = path.read_text(errors="replace")
        for m in re.finditer(pat, txt):
            addr = int(m[2], 16)
            if addr >= min_addr:
                out[m[1]] = (addr, ret, params)
    manifest = load_manifest(decomp)
    if manifest is not None:
        for row in manifest.get("code_trampolines", []):
            if len(row) >= 2:
                addr, name = int(row[0]), str(row[1])
                ret = str(row[2]) if len(row) >= 4 else "void"
                params = str(row[3]) if len(row) >= 4 else "void"
                out.setdefault(name, (addr, ret, params))
    return out


def _scan_window_slot_syms(decomp: Path, gen_dir: Path | None = None) -> dict[str, int]:
    code_ptrs = _scan_data_named_code_ptrs(decomp)
    slots: dict[str, int] = {}
    for rel in ("src/engine/slus/actor_owner_run_data_2.c", "src/engine/game/00/data.c"):
        path = _resident_table_path(decomp, rel, gen_dir)
        if not path.is_file():
            continue
        txt = _EXTERN_DECL_RE.sub("", COMMENT_RE.sub(" ", path.read_text(errors="replace")))
        for m in re.finditer(r"\bD_(801[CEFD][0-9A-F]{4})\b", txt):
            addr = int(m[1], 16)
            if addr >= 0x801CE400 and m[0] not in code_ptrs:
                slots[m[0]] = addr
    for bindings in SCENA_STATIC_TABLE_BINDINGS.values():
        for slot_sym, addr, _, _ in bindings:
            slots[slot_sym] = addr
    return slots


def _collect_image_sub_aliases(
    decomp: Path,
    img_dir: Path,
    img: str,
    files: list[Path],
    resident_images: set[str],
    slus_extra: dict[str, int],
    decomp_src: Path,
    m_img: dict | None,
    sdk: set[str],
    skip_global: set[str],
    referenced_syms: set[str],
) -> (
    tuple[
        dict[Path, list[tuple[str, str, int, int, int | None]]],
        dict[Path, set[str]],
        dict[Path, set[str]],
        dict[Path, str],
    ]
    | None
):
    if m_img is not None and "subsegments" in m_img:
        subsegments = [(int(s[0]), int(s[1]), str(s[2]), str(s[3])) for s in m_img["subsegments"]]
    else:
        subsegments = parse_splat_subsegments(decomp / "config" / img / "splat.yaml")
    data_subs = [s for s in subsegments if s[2] in (".data", ".rodata", "data")]
    toml_data, toml_sizes, h = _load_image_toml_data(
        decomp, img_dir, img, files, resident_images, slus_extra, decomp_src, m_img
    )
    ptr_aliases = m_img.get("ptr_aliases", []) if m_img is not None else []
    ptr_parents = {str(r[2]) for r in ptr_aliases}
    file_defs, file_statics, file_raws, defined_addrs, all_defined = _collect_image_file_defs(
        files, toml_data, data_subs, sdk, decomp_src, ptr_parents
    )
    if not defined_addrs and not ptr_aliases:
        return None
    func_addrs = sorted(a for a, _, _ in h.funcs)
    parent_spans = (
        _compute_parent_spans(defined_addrs, subsegments, func_addrs, file_raws, toml_sizes)
        if defined_addrs
        else []
    )
    if not parent_spans and not ptr_aliases:
        return None
    base_skip = all_defined | skip_global | {n for _, _, n in h.funcs}
    ptr_file_aliases, ptr_alias_syms = _match_ptr_aliases(
        ptr_aliases, file_defs, parent_spans, file_raws, toml_sizes, base_skip
    )
    per_file_aliases: dict[Path, list[tuple[str, str, int, int, int | None]]] = defaultdict(list)
    for df, items in ptr_file_aliases.items():
        per_file_aliases[df].extend(items)
    if parent_spans:
        sub_file_aliases = _match_sub_aliases(
            img, toml_data, parent_spans, base_skip | ptr_alias_syms, referenced_syms
        )
        for df, items in sub_file_aliases.items():
            per_file_aliases[df].extend(items)
    if not per_file_aliases:
        return None
    return per_file_aliases, file_defs, file_statics, file_raws


def write_sub_alias_wrappers(
    decomp: Path,
    units: list[dict],
    resident_images: set[str],
    gen_dir: Path,
    sdk: set[str],
    file_overrides: dict[str, str],
    sym_prefix: str = "",
    port_src: Path | None = None,
    ov_meta: dict[str, dict] | None = None,
) -> dict[str, dict]:
    """Emit wrapper .c files appending bounded __asm__ .set aliases after C variable definitions."""
    img_dir = gen_dir / "images"
    decomp_src = decomp / "src"
    alias_dir = gen_dir / "sub_aliases"
    alias_dir.mkdir(parents=True, exist_ok=True)

    by_image: dict[str, list[Path]] = defaultdict(list)
    for u in units:
        by_image[u["image"]].append(Path(u["file"]))

    referenced_syms = _scan_referenced_identifiers(units, decomp_src, port_src)
    spelled_d, _ = _scan_spelled_symbols(decomp)
    all_toml_data = _load_all_toml_data_addrs(decomp)
    slus_extra = {
        n: a for n, a in (spelled_d | all_toml_data).items() if 0x8017F44C <= a < 0x80183B78
    }
    ov_meta_path = gen_dir / "ov_meta.json"
    all_ov_meta = (
        ov_meta
        if ov_meta is not None
        else (json.loads(ov_meta_path.read_text()) if ov_meta_path.is_file() else {})
    )
    res_files = [Path(u["file"]) for u in units if u["image"] in resident_images]
    res_funcs, res_vars = _collect_resident_defs(
        img_dir, resident_images, res_files, sdk, decomp_src
    )
    res_defined = res_funcs | res_vars
    all_ov_vars = {
        v
        for info in all_ov_meta.values()
        for v in (*info.get("vars", []), *info.get("unprefixed_vars", []))
    }
    skip_global = (
        sdk
        | {c for _, _, c, _ in GROWN_GLOBALS}
        | {v for info in all_ov_meta.values() for v in info.get("unprefixed_vars", [])}
        | {f for info in all_ov_meta.values() for f in info.get("unprefixed_funcs", [])}
        | {f for info in all_ov_meta.values() for f in info.get("funcs", [])}
        | set(_scan_window_slot_syms(decomp, gen_dir))
        | set(_scan_data_named_code_ptrs(decomp))
    )

    manifest = load_manifest(decomp)
    manifest_imgs = (
        {im["id"]: im for im in manifest.get("images", [])} if manifest is not None else {}
    )

    # Pass 1: collect candidate sub-aliases per image so overlay sub-aliases can be
    # prefixed whenever they are address-named or collide across overlays / C vars.
    collected: list[
        tuple[
            str,
            bool,
            dict[Path, list[tuple[str, str, int, int, int | None]]],
            dict[Path, set[str]],
            dict[Path, set[str]],
            dict[Path, str],
        ]
    ] = []
    res_sub_syms: set[str] = set()
    ov_sub_owners: dict[str, set[str]] = defaultdict(set)
    for img, files in sorted(by_image.items()):
        res = _collect_image_sub_aliases(
            decomp,
            img_dir,
            img,
            files,
            resident_images,
            slus_extra,
            decomp_src,
            manifest_imgs.get(img),
            sdk,
            skip_global,
            referenced_syms,
        )
        if res is None:
            continue
        per_file_aliases, file_defs, file_statics, file_raws = res
        is_resident = img in resident_images
        collected.append((img, is_resident, per_file_aliases, file_defs, file_statics, file_raws))
        ov_info = {} if is_resident else all_ov_meta.get(img, {})
        ov_pref_vars = set(ov_info.get("vars", []))
        ov_unpref = set(ov_info.get("unprefixed_vars", []))
        ov_pref = "" if is_resident else overlay_prefix(img)
        for df, aliases in per_file_aliases.items():
            df_defs = file_defs.get(df, set())
            for sym, parent_name, *_ in aliases:
                if (
                    _resolve_alias_parent(
                        parent_name, is_resident, ov_pref, ov_pref_vars, ov_unpref, df_defs
                    )
                    is None
                ):
                    continue
                if is_resident:
                    res_sub_syms.add(sym)
                else:
                    ov_sub_owners[sym].add(img)

    ov_unpref_sub_syms = {
        sym
        for sym, owners in ov_sub_owners.items()
        if len(owners) == 1
        and sym not in all_ov_vars
        and sym not in res_defined
        and sym not in res_sub_syms
        and sym != "g_AreaLoad"
        and not D_ADDR_RE.match(sym)
        and not EXTENDED_D_RE.match(sym)
    }

    # Pass 2: emit wrappers (resident unprefixed; overlays prefixed unless single-owner named).
    emitted_resident_syms: set[str] = set()
    emitted_ov_syms: set[tuple[str, str]] = set()
    emitted_global_syms: set[str] = set()
    prefixed_sub_by_img: dict[str, set[str]] = defaultdict(set)
    emitted_meta: dict[str, dict] = {}
    file_idx = 0
    for img, is_resident, per_file_aliases, file_defs, file_statics, file_raws in collected:
        ov_info = {} if is_resident else all_ov_meta.get(img, {})
        ov_pref_vars = set(ov_info.get("vars", []))
        ov_unpref = set(ov_info.get("unprefixed_vars", []))
        for df, aliases in sorted(per_file_aliases.items()):
            file_idx += 1
            include_target = file_overrides.get(df.as_posix(), df.as_posix())
            wrap = _emit_file_sub_alias_wrapper(
                img,
                df,
                include_target,
                aliases,
                is_resident,
                ov_pref_vars,
                ov_unpref,
                file_defs.get(df, set()),
                file_statics.get(df, set()),
                emitted_resident_syms,
                emitted_ov_syms,
                emitted_global_syms,
                ov_unpref_sub_syms,
                prefixed_sub_by_img[img],
                emitted_meta,
                alias_dir,
                sym_prefix,
                file_idx,
                file_raws.get(df, ""),
            )
            if wrap is not None:
                file_overrides[df.as_posix()] = wrap

    for img, info in sorted(all_ov_meta.items()):
        if "header" in info:
            _write_overlay_prefix_header(img, info, prefixed_sub_by_img.get(img))

    write_if_changed(
        gen_dir / "sub_alias_syms.json", json.dumps(sorted(emitted_global_syms)) + "\n"
    )
    write_if_changed(
        gen_dir / "sub_alias_meta.json", json.dumps(emitted_meta, sort_keys=True) + "\n"
    )
    return emitted_meta


_RET_NOISE_RE = re.compile(r"\b(?:extern|static|inline|MATCH|NONMATCH|return\s+\d+)\b")


def _clean_ret_type(raw_ret: str) -> str:
    cleaned = _RET_NOISE_RE.sub(" ", raw_ret)
    return " ".join(cleaned.split()) or "void"


def collect_prototypes(decomp: Path) -> dict[str, tuple[str, str]]:
    """Collect function prototypes from decomp headers and C definitions: name -> (ret_type, params)."""
    protos: dict[str, tuple[str, str]] = {}
    for root_dir in (
        decomp / "include",
        decomp / "src/shared",
        decomp / "src/engine",
        decomp / "src/overlays",
    ):
        if not root_dir.is_dir():
            continue
        for p in sorted(root_dir.rglob("*.h")):
            txt = COMMENT_RE.sub(" ", p.read_text(errors="replace"))
            for m in PROTO_RE.finditer(txt):
                ret = _clean_ret_type(m.group(1))
                name = m.group(2)
                params = " ".join(m.group(3).split()) or "void"
                if name not in protos or (
                    protos[name] == ("void", "void") and (ret, params) != ("void", "void")
                ):
                    protos[name] = (ret, params)
    # Also scan non-static C function definitions so overlay functions without headers get real signatures.
    c_def_re = re.compile(
        r"^[ \t]*(?:(?:MATCH|NONMATCH)\s+)?((?:const\s+|volatile\s+|struct\s+|unsigned\s+|signed\s+)*"
        r"[A-Za-z_][A-Za-z0-9_]*[\s*]+?)([A-Za-z_][A-Za-z0-9_]*)\s*\(([^;{}()]*)\)\s*\{",
        re.M,
    )
    for root_dir in (decomp / "src/engine", decomp / "src/overlays"):
        if not root_dir.is_dir():
            continue
        for p in sorted(root_dir.rglob("*.c")):
            txt = COMMENT_RE.sub(" ", p.read_text(errors="replace"))
            for m in c_def_re.finditer(txt):
                raw_ret = m.group(1)
                if re.search(r"\bstatic\b", raw_ret):
                    continue
                ret = _clean_ret_type(raw_ret)
                name = m.group(2)
                params = " ".join(m.group(3).split()) or "void"
                if name not in protos or (
                    protos[name] == ("void", "void") and (ret, params) != ("void", "void")
                ):
                    protos[name] = (ret, params)
    return protos


_SCRATCHPAD_FIELD_SPANS: tuple[tuple[int, int, str], ...] = (
    (0x10, 0x14, "area_load_record"),
    (0x14, 0x34, "vectors"),
    (0x34, 0x38, "screen"),
    (0x38, 0x3A, "emit_extent"),
    (0x3A, 0x3C, "emit_mode"),
    (0x3C, 0x40, "unk_3C"),
    (0x40, 0x44, "rim_screen"),
    (0x44, 0x48, "self"),
    (0x48, 0x400, "unk_48"),
)


def _resolve_scratchpad_target(off: int) -> tuple[str, int | str]:
    if off < 0x10:
        return ("bof3_psx_scratchpad", off)
    for start, end, field in _SCRATCHPAD_FIELD_SPANS:
        if off < end:
            delta = off - start
            expr = f"offsetof(ScratchPad, {field})" + (f" + 0x{delta:X}" if delta else "")
            return ("bof3_psx_scratchpad", expr)
    return ("bof3_psx_scratchpad", off)


_FLAT_BSS_SLABS: dict[str, tuple[int, int]] = {
    "bof3_slus_bss_1": (0x80140000, 0x80149C00),
    "bof3_slus_bss_2": (0x80183B78, 0x80195800),
    "bof3_game_bss": (0x80195800, 0x801CE400),
    "bof3_overlay_bss": (0x801CE400, 0x801FF000),
}


def _estimate_host_type_size_64(type_str: str, ps1_size: int) -> int:
    """Return a conservative lower bound on the 64-bit host byte width of a manifest grown type."""
    dims = [int(d, 0) for d in re.findall(r"\[\s*(\d+|0x[0-9a-fA-F]+)\s*\]", type_str)]
    count = 1
    for d in dims:
        count *= d
    base = re.sub(r"\[[^\]]*\]", "", type_str).strip()
    if "*" in base or re.search(
        r"\b(?:sptr|uptr|Callback|AreaActionCallback|ActorStepCallback)\b", base
    ):
        return max(ps1_size, count * 8)
    # Any non-pointer type listed in manifest grown_globals contains at least one 4->8 byte pointer.
    return ps1_size + (count * 4)


def _validate_grown_globals_coverage(
    manifest: dict | None,
    alias_entries: list[tuple[str, str, int | str]],
    all_symbol_addrs: dict[str, int],
) -> None:
    """Fail codegen if any flat-slab BSS alias has a manifest type wider on 64-bit than its gap."""
    if not manifest or not manifest.get("grown_globals"):
        return
    grown_by_name: dict[str, tuple[int, int, str]] = {}
    for g in manifest["grown_globals"]:
        addr = int(g["addr"])
        ps1_size = int(g.get("size", 4))
        ty = str(g.get("type", ""))
        name = str(g["name"])
        grown_by_name[name] = (addr, ps1_size, ty)

    slab_addrs: dict[str, set[int]] = {slab: set() for slab in _FLAT_BSS_SLABS}
    for addr in (*all_symbol_addrs.values(), *(a for a, _, _, _ in GROWN_GLOBALS)):
        for slab, (lo, hi) in _FLAT_BSS_SLABS.items():
            if lo <= addr < hi:
                slab_addrs[slab].add(addr)
                break
    sorted_slab_addrs = {slab: sorted(addrs) for slab, addrs in slab_addrs.items()}

    errors: list[str] = []
    for name, base, off in alias_entries:
        if base not in _FLAT_BSS_SLABS or not isinstance(off, int):
            continue
        entry = grown_by_name.get(name)
        if entry is None:
            continue
        slab_lo, slab_hi = _FLAT_BSS_SLABS[base]
        addr = slab_lo + off
        _, ps1_size, ty = entry
        host_size = _estimate_host_type_size_64(ty, ps1_size)
        addrs = sorted_slab_addrs[base]
        next_addr = next((a for a in addrs if a > addr), slab_hi)
        gap = next_addr - addr
        if host_size > gap:
            errors.append(
                f"{name} at 0x{addr:08X} ({ty}, 64-bit size >= {host_size}B > gap {gap}B in {base})"
            )
    if errors:
        joined = "\n  - ".join(errors)
        raise RuntimeError(
            "Flat BSS alias(es) narrower than their 64-bit manifest type; add to GROWN_GLOBALS:\n"
            f"  - {joined}"
        )


def _grown_globals_for_manifest(manifest: dict | None) -> list[tuple[int, int, str, str]]:
    if manifest is None:
        return list(GROWN_GLOBALS)
    names = {str(g.get("name", "")) for g in manifest.get("grown_globals", [])}
    out: list[tuple[int, int, str, str]] = []
    for addr, size, cname, decl in GROWN_GLOBALS:
        if cname == "g_ActorPool" and "g_Actors" in names:
            out.append((addr, size, "g_Actors", "Actor g_Actors[34];"))
            continue
        if cname == "g_BattleEnemyBattlers" and "g_BattleEventSlots" in names:
            out.append(
                (
                    0x801EB630,
                    8 * 0x118,
                    "g_BattleEnemyBattlers",
                    "EnemyBattler g_BattleEnemyBattlers[8];",
                )
            )
            continue
        out.append((addr, size, cname, decl))
    return out


def _resolve_bss_target(addr: int, use_g_actors: bool = False) -> tuple[str, int | str] | None:
    if addr in GROWN_SUBFIELD_MAP:
        base, off = GROWN_SUBFIELD_MAP[addr]
        if use_g_actors and base == "g_ActorPool":
            base = "g_Actors"
            if isinstance(off, str):
                off = off.replace("offsetof(ActorPool, split.party)", "(30u * sizeof(Actor))")
        return (base, off)
    # Check if addr falls inside ScrollActor before 0x80143F94 (all offsets < 0x4C are identical!)
    if 0x80143F48 <= addr < 0x80143F94:
        return ("g_ScrollActor", addr - 0x80143F48)
    # Check if addr falls inside BattleState before 0x8014637C (all offsets < 0x9C are identical!)
    if 0x801462E0 <= addr < 0x8014637C:
        return ("g_Battle", addr - 0x801462E0)
    # Check if addr falls inside MessageState before 0x801490AC (offsets < 0x0C are identical!)
    if 0x801490A0 <= addr < 0x801490AC:
        return ("g_UIMessageState", addr - 0x801490A0)
    # Check if addr falls inside ScratchPad 0x1F800000..0x1F800400 (portable LP64/LLP64 offsetof)
    if 0x1F800000 <= addr < 0x1F800400:
        return _resolve_scratchpad_target(addr - 0x1F800000)
    # Arenas 0x80010000..0x80140000
    if 0x80010000 <= addr < 0x80140000:
        return ("bof3_psx_arenas", addr - 0x80010000)
    # SLUS BSS slab 1: 0x80140000..0x80149C00
    if 0x80140000 <= addr < 0x80149C00:
        return ("bof3_slus_bss_1", addr - 0x80140000)
    # SLUS BSS slab 2: 0x80183B78..0x80195800
    if 0x80183B78 <= addr < 0x80195800:
        return ("bof3_slus_bss_2", addr - 0x80183B78)
    # GAME.EMI #0 BSS slab: 0x80195800..0x801CE400
    if 0x80195800 <= addr < 0x801CE400:
        return ("bof3_game_bss", addr - 0x80195800)
    # Shared overlay BSS slab: 0x801CE400..0x801FF000
    if 0x801CE400 <= addr < 0x801FF000:
        return ("bof3_overlay_bss", addr - 0x801CE400)
    return None


def _load_manifest_spelled_symbols(
    manifest: dict | None,
) -> tuple[dict[str, int], dict[str, int]]:
    d_syms: dict[str, int] = {}
    f_syms: dict[str, int] = {}
    if manifest is None or "addr_data_symbols" not in manifest:
        return d_syms, f_syms
    raw_ads = manifest["addr_data_symbols"]
    if isinstance(raw_ads, dict):
        for name, addr in raw_ads.items():
            d_syms[str(name)] = int(addr)
    else:
        for row in raw_ads:
            if len(row) >= 2:
                d_syms[str(row[1])] = int(row[0])
    for row in manifest.get("code_trampolines", []):
        if len(row) >= 2 and FUNC_ADDR_RE.match(str(row[1])):
            f_syms[str(row[1])] = int(row[0])
    for img in manifest.get("images", []):
        for row in img.get("imports", []):
            if len(row) >= 2 and FUNC_ADDR_RE.match(str(row[1])):
                f_syms[str(row[1])] = int(row[0])
    return d_syms, f_syms


def _scan_spelled_symbols(decomp: Path) -> tuple[dict[str, int], dict[str, int]]:
    d_syms, f_syms = _load_manifest_spelled_symbols(load_manifest(decomp))
    f_re = re.compile(r"\bfunc_([0-9A-F]{8})\b")
    for root_dir in (decomp / "src", decomp / "include"):
        for p in root_dir.rglob("*"):
            if p.suffix not in (".c", ".h"):
                continue
            txt = p.read_text(errors="replace")
            for m in EXTENDED_D_RE.finditer(txt):
                d_syms.setdefault(m[1], int(m[2], 16))
            for m in f_re.finditer(txt):
                f_syms.setdefault(m[0], int(m[1], 16))
    return d_syms, f_syms


def _load_all_toml_data_addrs(decomp: Path) -> dict[str, int]:
    """Load all non-func symbol addresses from port_manifest.json or config/symbols/*.toml."""
    manifest = load_manifest(decomp)
    if manifest is not None:
        out: dict[str, int] = {}
        for img in manifest.get("images", []):
            for row in img.get("data", []):
                out.setdefault(str(row[1]), int(row[0]))
        return out
    import tomllib

    out = {}
    for p in sorted((decomp / "config/symbols").glob("*.toml")):
        data = tomllib.loads(p.read_text())
        for tbl in data.values():
            if not isinstance(tbl, dict):
                continue
            for name, row in tbl.items():
                if isinstance(row, dict) and "addr" in row and row.get("type") != "func":
                    out.setdefault(name, int(row["addr"]))
    return out


def _emit_resident_bss_c(
    out_path: Path,
    alias_entries: list[tuple[str, str, int | str]],
    window_slot_names: list[str],
    sym_prefix: str,
    grown_globals: list[tuple[int, int, str, str]] | None = None,
) -> None:
    grown_list = GROWN_GLOBALS if grown_globals is None else grown_globals
    extra_inc = (
        ['#include "overlays/battle/battle.h"']
        if any(cname == "g_BattleEventSlots" for _, _, cname, _ in grown_list)
        else []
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
        *extra_inc,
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
        "/* Verify wire-format POD structs remain PS1-exact on 64-bit. */",
        "DECOMP_STATIC_ASSERT(pod_SaveData, sizeof(SaveData) == 0x10B0);",
        "DECOMP_STATIC_ASSERT(pod_GfxFrame, sizeof(GfxFrame) == 0x90);",
        "DECOMP_STATIC_ASSERT(pod_EMIStream, sizeof(EMIStream) == 0x32C);",
        "DECOMP_STATIC_ASSERT(pod_POLY_FT4, sizeof(POLY_FT4) == 0x28);",
        "",
        "uint8_t D_80150000;",
        "uint8_t D_8016432C;",
        "",
        "uint8_t bof3_psx_arenas[0x130000] BOF3_BSS_SLAB_ATTR = {0};",
        "uint8_t bof3_psx_scratchpad[0x410] BOF3_BSS_SLAB_ATTR = {0};",
        "POLY_FT4 g_AreaCellPrims[1024][2] BOF3_BSS_SLAB_ATTR = {0};",
        "",
        "uint8_t bof3_slus_bss_1[0x9C00] BOF3_BSS_SLAB_ATTR = {0};",
        "uint8_t bof3_slus_bss_2[0x11C88] BOF3_BSS_SLAB_ATTR = {0};",
        "uint8_t bof3_game_bss[0x38C00] BOF3_BSS_SLAB_ATTR = {0};",
        "uint8_t bof3_overlay_bss[0x30C00] BOF3_BSS_SLAB_ATTR = {0};",
        "",
    ]
    aliased_bases = {base for _, base, _ in alias_entries}
    for _, _, cname, decl in grown_list:
        if cname in aliased_bases:
            init = "0" if ("*" in decl and "[" not in decl) else "{0}"
            lines.append(f"{decl.rstrip(';')} BOF3_BSS_SLAB_ATTR = {init};")
        else:
            lines.append(decl)

    if window_slot_names:
        lines.append("")
        for wname in window_slot_names:
            lines.append(f"extern uint8_t {wname}[0x{WINDOW_SLOT_BYTES:X}];")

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
        "    {bof3_slus_bss_1, sizeof(bof3_slus_bss_1), NULL, NULL},",
        "    {bof3_slus_bss_2, sizeof(bof3_slus_bss_2), NULL, NULL},",
        "    {bof3_game_bss, sizeof(bof3_game_bss), NULL, NULL},",
        "    {bof3_overlay_bss, sizeof(bof3_overlay_bss), NULL, NULL},",
        "    {g_AreaCellPrims, sizeof(g_AreaCellPrims), NULL, NULL},",
    ]
    for _, _, cname, _ in grown_list:
        lines.append(f"    {{&{cname}, sizeof({cname}), NULL, NULL}},")
    for wname in window_slot_names:
        lines.append(f"    {{{wname}, sizeof({wname}), NULL, NULL}},")
    lines += [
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
            lines.extend(_format_alias_asm(sym, rhs, offset, sym_prefix, is_global=True))
        elif offset == "0":
            lines.extend(_format_alias_asm(sym, f"{p}{base}", 0, sym_prefix, is_global=True))
        else:
            expr_aliases.append((sym, base, offset))
    if expr_aliases:
        lines += [
            "",
            "/* Grown-struct subfield aliases computed via C offsetof() at compile time. */",
            "static __attribute__((used)) void bof3_emit_grown_aliases(void) {",
        ]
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


def _emit_trampoline(name: str, addr: int, ret: str, params: str) -> list[str]:
    """Emit a portable type-safe C trampoline calling bof3_resolve_fn(addr)."""
    # Normalize parameter list to assign names a0, a1, ...
    if params == "void" or not params.strip():
        sig_params = "void"
        call_args = ""
        fn_params = "void"
    else:
        parts = [p.strip() for p in params.split(",")]
        sig_list = []
        call_list = []
        fn_list = []
        for i, p in enumerate(parts):
            if p == "...":
                # Fallback: shouldn't occur in game code
                continue
            # Extract type by stripping trailing identifier if present
            # e.g. "s32 entry_x" -> type "s32", "u8* patch" -> type "u8*", "MenuPanelTask* task" -> "MenuPanelTask*"
            m = re.match(r"^(.*?[\s*])([A-Za-z_][A-Za-z0-9_]*)$", p)
            if m and m.group(2) not in (
                "void",
                "int",
                "char",
                "short",
                "long",
                "unsigned",
                "signed",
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
                "bool",
            ):
                ty = m.group(1).strip()
            else:
                ty = p
            sig_list.append(f"{ty} a{i}")
            call_list.append(f"a{i}")
            fn_list.append(ty)
        sig_params = ", ".join(sig_list)
        call_args = ", ".join(call_list)
        fn_params = ", ".join(fn_list)

    slot = f"bof3_slot_{addr:08X}"
    lines = [
        f"{ret} {name}({sig_params}) {{",
        f"    typedef {ret} (*Fn)({fn_params});",
        f"    const void* target = {slot};",
        f'    if (target == (const void*)0) {{ bof3_unbound_call(0x{addr:08X}u, "{name}"); }}',
    ]
    if ret == "void":
        lines.append(f"    ((Fn)target)({call_args});")
    else:
        lines.append(f"    return ((Fn)target)({call_args});")
    lines.append("}")
    return lines


def _collect_symbol_maps(
    img_dir: Path,
    resident_images: list[str],
    ov_meta: dict[str, dict],
    sdk: set[str],
) -> tuple[
    dict[str, int],
    dict[str, int],
    dict[str, list[tuple[str, int, str]]],
    dict[str, list[tuple[str, int, str]]],
    dict[str, int],
]:
    res_data_addrs: dict[str, int] = {}
    res_func_addrs: dict[str, int] = {}
    for im in resident_images:
        h = image_headers.load(img_dir, im)
        for a, n in h.data:
            if n not in sdk and n != "__main":
                res_data_addrs.setdefault(n, a)
        for a, _, n in h.funcs:
            if n not in sdk and n != "__main":
                res_func_addrs.setdefault(n, a)
        for a, n in h.imports:
            if n not in sdk and n not in res_data_addrs:
                res_func_addrs.setdefault(n, a)

    ov_func_by_name: dict[str, list[tuple[str, int, str]]] = defaultdict(list)
    ov_var_by_name: dict[str, list[tuple[str, int, str]]] = defaultdict(list)
    ov_all_imports: dict[str, int] = {}
    for img, info in sorted(ov_meta.items()):
        h = image_headers.load(img_dir, img)
        pref = info["prefix"]
        def_funcs = set(info["funcs"])
        def_vars = set(info["vars"])
        for a, _, n in h.funcs:
            if n in def_funcs:
                ov_func_by_name[n].append((img, a, pref + n))
        for a, n in h.data:
            if n in def_vars:
                ov_var_by_name[n].append((img, a, pref + n))
        for a, n in h.imports:
            if n not in sdk:
                ov_all_imports.setdefault(n, a)
    return res_data_addrs, res_func_addrs, ov_func_by_name, ov_var_by_name, ov_all_imports


def _collect_trampoline_syms(
    decomp: Path,
    window_slot_syms: dict[str, int],
    tramp_exclude: set[str],
    res_data_addrs: dict[str, int],
    res_func_addrs: dict[str, int],
    spelled_f: dict[str, int],
    ov_all_imports: dict[str, int],
    ov_func_by_name: dict[str, list[tuple[str, int, str]]],
    ov_var_by_name: dict[str, list[tuple[str, int, str]]],
) -> tuple[dict[str, int], dict[str, tuple[int, str, str]]]:
    tramp_syms: dict[str, int] = {n: a for n, a in res_func_addrs.items() if n not in tramp_exclude}
    for n, a in spelled_f.items():
        if n not in tramp_exclude:
            tramp_syms.setdefault(n, a)
    for n, a in ov_all_imports.items():
        if n not in tramp_exclude and (n in ov_func_by_name or FUNC_ADDR_RE.match(n)):
            tramp_syms.setdefault(n, a)
    for n, locs in ov_func_by_name.items():
        if n not in tramp_exclude:
            tramp_syms.setdefault(n, locs[0][1])
    for n in list(tramp_syms):
        if (
            (n in res_data_addrs or n in window_slot_syms or n in ov_var_by_name)
            and n not in ov_func_by_name
            and not FUNC_ADDR_RE.match(n)
        ):
            del tramp_syms[n]

    data_code_ptrs = _scan_data_named_code_ptrs(decomp)
    for n, (addr, _, _) in data_code_ptrs.items():
        if n not in tramp_exclude:
            tramp_syms[n] = addr
    return tramp_syms, data_code_ptrs


def _emit_overlay_windows_and_trampolines(
    decomp: Path,
    gen_dir: Path,
    window_slot_syms: dict[str, int],
    res_defined: set[str],
    grown_names: set[str],
    ov_unprefixed_vars: set[str],
    ov_unprefixed_funcs: set[str],
    res_data_addrs: dict[str, int],
    res_func_addrs: dict[str, int],
    spelled_f: dict[str, int],
    ov_all_imports: dict[str, int],
    ov_func_by_name: dict[str, list[tuple[str, int, str]]],
    ov_var_by_name: dict[str, list[tuple[str, int, str]]],
    sdk: set[str],
) -> tuple[dict[str, int], list[str]]:
    win_lines = [
        "#include <stdint.h>",
        '#include "common.h"',
        '#include "area/map.h"',
        "",
    ]
    emitted_window_slots: list[str] = []
    for name in sorted(window_slot_syms):
        if name not in res_defined and name not in grown_names and name not in ov_unprefixed_vars:
            win_lines.append(
                f"uint8_t {name}[0x{WINDOW_SLOT_BYTES:X}] __attribute__((aligned(16)));"
            )
            emitted_window_slots.append(name)
    write_if_changed(gen_dir / "overlay_windows.c", "\n".join(win_lines) + "\n")

    tramp_exclude = (
        res_defined
        | sdk
        | grown_names
        | ov_unprefixed_vars
        | ov_unprefixed_funcs
        | {"__main", "SetInitPadFlag", "PAD_init"}
    )
    tramp_syms, data_code_ptrs = _collect_trampoline_syms(
        decomp,
        window_slot_syms,
        tramp_exclude,
        res_data_addrs,
        res_func_addrs,
        spelled_f,
        ov_all_imports,
        ov_func_by_name,
        ov_var_by_name,
    )

    protos = collect_prototypes(decomp)
    tramp_lines = [
        '#include "common.h"',
        '#include "battle/functions.h"',
        '#include "game/state.h"',
        '#include "menu/panel.h"',
        '#include "sys/actor.h"',
        "",
    ]
    for addr in sorted(set(tramp_syms.values())):
        tramp_lines.append(f"const void* bof3_slot_{addr:08X} = (const void*)0;")
    if tramp_syms:
        tramp_lines.append("")
    for name in sorted(tramp_syms):
        if name in protos:
            ret, params = _normalize_trampoline_sig(*protos[name])
        elif name in data_code_ptrs:
            _, ret, params = data_code_ptrs[name]
        else:
            ret, params = "void", "void"
        tramp_lines += _emit_trampoline(name, tramp_syms[name], ret, params)
    write_if_changed(gen_dir / "overlay_trampolines.c", "\n".join(tramp_lines) + "\n")
    write_if_changed(
        gen_dir / "tramp_syms.json",
        json.dumps({n: tramp_syms[n] for n in sorted(tramp_syms)}, sort_keys=True) + "\n",
    )
    return tramp_syms, emitted_window_slots


def generate_native_sources(
    decomp: Path,
    gen_dir: Path,
    resident_images: list[str],
    sdk: set[str],
    units: list[dict],
    sym_prefix: str = "",
) -> None:
    """Generate resident_bss.c, overlay_trampolines.c, overlay_windows.c, program_images.cpp."""
    img_dir = gen_dir / "images"
    res_set = set(resident_images)
    ov_meta = json.loads((gen_dir / "ov_meta.json").read_text())

    res_c_files = [Path(u["file"]) for u in units if u["image"] in res_set]
    res_def_funcs, res_def_vars = _collect_resident_defs(
        img_dir, resident_images, res_c_files, sdk, decomp / "src"
    )
    res_defined = res_def_funcs | res_def_vars
    ov_unprefixed_vars = {v for info in ov_meta.values() for v in info.get("unprefixed_vars", [])}
    ov_unprefixed_funcs = {f for info in ov_meta.values() for f in info.get("unprefixed_funcs", [])}
    manifest = load_manifest(decomp)
    grown_list = _grown_globals_for_manifest(manifest)
    use_g_actors = any(cname == "g_Actors" for _, _, cname, _ in grown_list)
    grown_names = {cname for _, _, cname, _ in grown_list}

    res_data_addrs, res_func_addrs, ov_func_by_name, ov_var_by_name, ov_all_imports = (
        _collect_symbol_maps(img_dir, resident_images, ov_meta, sdk)
    )
    spelled_d, spelled_f = _scan_spelled_symbols(decomp)
    window_slot_syms = _scan_window_slot_syms(decomp, gen_dir)

    tramp_syms, emitted_window_slots = _emit_overlay_windows_and_trampolines(
        decomp,
        gen_dir,
        window_slot_syms,
        res_defined,
        grown_names,
        ov_unprefixed_vars,
        ov_unprefixed_funcs,
        res_data_addrs,
        res_func_addrs,
        spelled_f,
        ov_all_imports,
        ov_func_by_name,
        ov_var_by_name,
        sdk,
    )

    sub_alias_path = gen_dir / "sub_alias_syms.json"
    sub_alias_syms = (
        set(json.loads(sub_alias_path.read_text())) if sub_alias_path.is_file() else set()
    )
    alias_entries: list[tuple[str, str, int | str]] = []
    emitted_aliases: set[str] = set()
    already_defined = (
        res_defined
        | grown_names
        | ov_unprefixed_vars
        | ov_unprefixed_funcs
        | sub_alias_syms
        | set(window_slot_syms)
        | set(tramp_syms)
        | sdk
        | {
            "__main",
            "SetInitPadFlag",
            "PAD_init",
            "D_80150000",
            "D_8016432C",
            "g_AreaCellPrims",
            "bof3_psx_arenas",
            "bof3_psx_scratchpad",
            "bof3_slus_bss_1",
            "bof3_slus_bss_2",
            "bof3_game_bss",
            "bof3_overlay_bss",
        }
    )

    def add_aliases(mapping: dict[str, int]) -> None:
        for name, addr in sorted(mapping.items()):
            if name in already_defined or name in emitted_aliases:
                continue
            target = _resolve_bss_target(addr, use_g_actors=use_g_actors)
            if target is not None:
                emitted_aliases.add(name)
                alias_entries.append((name, target[0], target[1]))

    manifest_aliases = (
        {
            str(row["symbol"]): int(row["addr"])
            for row in manifest.get("aliases", {}).values()
            if row.get("symbol")
        }
        if manifest is not None
        else {}
    )
    all_toml_addrs = _load_all_toml_data_addrs(decomp)
    add_aliases(res_data_addrs)
    add_aliases(ov_all_imports)
    add_aliases(spelled_d)
    add_aliases(all_toml_addrs)
    add_aliases(manifest_aliases)
    add_aliases(
        {
            "g_ScratchPad": 0x1F800000,
            "g_ScratchPadVectors": 0x1F800014,
            "g_ScratchPadVectorHalves": 0x1F800014,
            "g_Self": 0x1F800044,
        }
    )

    all_symbol_addrs = {**all_toml_addrs, **spelled_d, **ov_all_imports, **res_data_addrs}
    _validate_grown_globals_coverage(manifest, alias_entries, all_symbol_addrs)

    _emit_resident_bss_c(
        gen_dir / "resident_bss.c",
        alias_entries,
        emitted_window_slots,
        sym_prefix,
        grown_globals=grown_list,
    )
    _emit_program_images_cpp(
        gen_dir / "program_images.cpp",
        img_dir,
        resident_images,
        res_def_funcs,
        ov_meta,
        window_slot_syms,
        sdk,
        set(tramp_syms.values()),
    )


_SAFE_TYPES = {
    "void",
    "char",
    "short",
    "int",
    "long",
    "signed",
    "unsigned",
    "const",
    "volatile",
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
    "bool",
    "Callback",
    "MenuPanelTask",
    "Actor",
    "PartyMember",
    "SVECTOR",
    "VECTOR",
    "MATRIX",
    "Coord",
    "ItemCategory",
    "BattleEffectMode",
    "BattleRange",
    "EnemyBattler",
    "SPRT",
    "POLY_F3",
    "POLY_F4",
    "POLY_FT3",
    "POLY_FT4",
    "POLY_G3",
    "POLY_G4",
    "POLY_GT3",
    "POLY_GT4",
    "TILE",
    "RECT",
    "CVECTOR",
    "DVECTOR",
}


def _normalize_c_type(part: str, is_param: bool) -> str | None:
    """Normalize a C return/parameter type for overlay_trampolines.c.

    Unknown pointer types (e.g. FallingSpark*, BattleRange*) are normalized to
    `const void*` / `void*` since all object pointers share the same C ABI.
    """
    part = part.strip()
    if not part or part == "void":
        return "void"
    if part == "...":
        return None
    if "*" in part:
        # Preserve pointer-ness; if the base type is unknown, erase to void* (preserving const).
        star_idx = part.find("*")
        prefix = part[:star_idx].strip()
        stars = "".join(ch for ch in part[star_idx:] if ch == "*")
        tokens = re.findall(r"[A-Za-z_][A-Za-z0-9_]*", prefix)
        base_tokens = [
            t for t in tokens if t not in ("const", "volatile", "struct", "union", "enum")
        ]
        if base_tokens and all(t in _SAFE_TYPES for t in base_tokens):
            return part
        const_prefix = "const " if "const" in tokens else ""
        return f"{const_prefix}void{stars}"
    tokens = re.findall(r"[A-Za-z_][A-Za-z0-9_]*", part)
    if not tokens:
        return None
    if is_param and len(tokens) >= 2 and tokens[-1] not in _SAFE_TYPES:
        type_tokens = tokens[:-1]
    else:
        type_tokens = tokens
    if all(t in _SAFE_TYPES for t in type_tokens):
        return part
    return None


def _normalize_trampoline_sig(ret: str, params: str) -> tuple[str, str]:
    norm_ret = _normalize_c_type(ret, is_param=False)
    if norm_ret is None:
        return "void", "void"
    if params == "void" or not params.strip():
        return norm_ret, "void"
    out_params: list[str] = []
    for p in params.split(","):
        norm_p = _normalize_c_type(p, is_param=True)
        if norm_p is None:
            return "void", "void"
        out_params.append(norm_p)
    return norm_ret, ", ".join(out_params)


def _types_known(ret: str, params: str) -> bool:
    norm_ret = _normalize_c_type(ret, is_param=False)
    if norm_ret is None:
        return False
    if params == "void" or not params.strip():
        return True
    return all(_normalize_c_type(p, is_param=True) is not None for p in params.split(","))


def _binding_copy_size(
    addr: int, name: str, sorted_addrs: list[int], addr_index: dict[int, int]
) -> str:
    """Compute portable byte-size expression for an overlay window data binding without OOB reads."""
    if name == "g_AreaLoad":
        return "(17u * sizeof(void*))"
    idx = addr_index[addr]
    ps1_span = sorted_addrs[idx + 1] - addr if idx + 1 < len(sorted_addrs) else 0x88
    if ps1_span <= 0:
        ps1_span = 0x88
    # Pointer-array tables (Callback[] / script pointer tables) scale with host pointer size.
    if name.endswith(("Handlers", "Scripts")):
        return (
            f"std::min<std::size_t>(((0x{ps1_span:X}u / 4u) * sizeof(void*)), "
            f"0x{WINDOW_SLOT_BYTES:X}u)"
        )
    return f"0x{min(ps1_span, WINDOW_SLOT_BYTES):X}u"


def _collect_program_image_entries(
    img_dir: Path,
    resident_images: list[str],
    res_def_funcs: set[str],
    ov_meta: dict[str, dict],
    addr_to_win_slot: dict[int, str],
    sdk: set[str],
) -> list[dict]:
    images_out: list[dict] = []
    for im in resident_images:
        h = image_headers.load(img_dir, im)
        fns = [
            (a, sz, n, n, None)
            for a, sz, n in sorted(h.funcs)
            if n in res_def_funcs and n not in sdk
        ]
        begin, end = h.code
        layout = (
            (h.load, h.module_id, begin, end) if im.startswith("emi/") else (0, h.module_id, 0, 0)
        )
        images_out.append(
            {
                "name": im,
                "disc_id": h.disc_id,
                "funcs": fns,
                "bindings": [],
                "mutable_regions": [],
                "layout": layout,
            }
        )

    for im, info in sorted(ov_meta.items()):
        h = image_headers.load(img_dir, im)
        pref = info["prefix"]
        def_funcs = set(info["funcs"])
        unpref_funcs = set(info.get("unprefixed_funcs", []))
        static_slots: dict[str, str] = info.get("static_fn_slots", {})
        window_bindings: list[list[str]] = info.get("window_bindings", [])
        def_vars = set(info["vars"])
        fns: list[tuple[int, int, str, str | None, str | None]] = []
        for a, sz, n in sorted(h.funcs):
            if n in sdk:
                continue
            if n in def_funcs:
                fns.append((a, sz, pref + n, pref + n, None))
            elif n in unpref_funcs:
                fns.append((a, sz, n, n, None))
            elif n in static_slots:
                fns.append((a, sz, pref + n, None, static_slots[n]))
        sorted_addrs = sorted({a for a, _ in h.data} | {a for a, _, _ in h.funcs} | {h.code[1]})
        addr_index = {a: i for i, a in enumerate(sorted_addrs)}
        bindings: list[tuple[str, str | None, str, str | None, str | None]] = []
        bound_win_slots: set[str] = set()
        for slot_sym, dptr_sym, dsz_sym in window_bindings:
            bound_win_slots.add(slot_sym)
            bindings.append((slot_sym, None, "0u", dptr_sym, dsz_sym))
        for a, n in sorted(h.data):
            if a not in addr_to_win_slot:
                continue
            if _AREA_IMG_RE.match(im) or _SCENA_IMG_RE.match(im):
                continue
            slot_sym = addr_to_win_slot[a]
            if slot_sym not in bound_win_slots and n in def_vars:
                bound_win_slots.add(slot_sym)
                bindings.append(
                    (
                        slot_sym,
                        pref + n,
                        _binding_copy_size(a, n, sorted_addrs, addr_index),
                        None,
                        None,
                    )
                )
        begin, end = h.code
        images_out.append(
            {
                "name": im,
                "disc_id": h.disc_id,
                "funcs": fns,
                "bindings": bindings,
                "mutable_regions": list(info.get("mutable_regions", [])),
                "layout": (h.load, h.module_id, begin, end),
            }
        )
    return images_out


def _emit_program_image_arrays(images_out: list[dict], tramp_set: set[int]) -> list[str]:
    lines: list[str] = []
    for idx, img in enumerate(images_out):
        if img["funcs"]:
            lines.append(f"const engine::ImageFunction kImageFns{idx}[] = {{")
            for addr, size, name, sym, slot in img["funcs"]:
                import_ref = f"&bof3_slot_{addr:08X}" if addr in tramp_set else "nullptr"
                if sym is not None:
                    lines.append(
                        f'    {{0x{addr:08X}u, 0x{size:X}u, "{name}", '
                        f"reinterpret_cast<const void*>(&{sym}), nullptr, {import_ref}}},"
                    )
                else:
                    lines.append(
                        f'    {{0x{addr:08X}u, 0x{size:X}u, "{name}", nullptr, &{slot}, {import_ref}}},'
                    )
            lines += ["};", ""]
        if img["bindings"]:
            lines.append(f"const engine::OverlayDataBinding kImageBinds{idx}[] = {{")
            for dest, src, sz, dptr, dsz in img["bindings"]:
                if dptr is not None and dsz is not None:
                    lines.append(f"    {{{dest}, nullptr, 0u, &{dptr}, &{dsz}}},")
                else:
                    lines.append(f"    {{{dest}, {src}, {sz}, nullptr, nullptr}},")
            lines += ["};", ""]
        if img["mutable_regions"]:
            lines.append(f"const engine::StateRegion kImageMut{idx}[] = {{")
            for mptr, msz in img["mutable_regions"]:
                lines.append(f"    {{nullptr, 0u, &{mptr}, &{msz}}},")
            lines += ["};", ""]
    return lines


def _emit_program_images_cpp(
    out_path: Path,
    img_dir: Path,
    resident_images: list[str],
    res_def_funcs: set[str],
    ov_meta: dict[str, dict],
    window_slot_syms: dict[str, int],
    sdk: set[str],
    tramp_addrs: set[int] | None = None,
) -> None:
    addr_to_win_slot = {addr: name for name, addr in window_slot_syms.items()}
    images_out = _collect_program_image_entries(
        img_dir, resident_images, res_def_funcs, ov_meta, addr_to_win_slot, sdk
    )

    tramp_set = tramp_addrs or set()
    fn_decls = sorted({sym for img in images_out for _, _, _, sym, _ in img["funcs"] if sym})
    import_slot_addrs = sorted(
        {addr for img in images_out for addr, _, _, _, _ in img["funcs"] if addr in tramp_set}
    )
    slot_decls = sorted(
        {slot for img in images_out for _, _, _, _, slot in img["funcs"] if slot}
        | {dptr for img in images_out for _, _, _, dptr, _ in img["bindings"] if dptr}
    )
    mptr_decls = sorted({mptr for img in images_out for mptr, _ in img["mutable_regions"]})
    dsz_decls = sorted(
        {dsz for img in images_out for _, _, _, _, dsz in img["bindings"] if dsz}
        | {msz for img in images_out for _, msz in img["mutable_regions"]}
    )
    var_decls = sorted(
        {
            sym
            for img in images_out
            for dest, src, _, _, _ in img["bindings"]
            for sym in (dest, src)
            if sym
        }
    )

    lines = [
        '#include "engine/images.h"',
        "",
        "#include <algorithm>",
        "#include <cstddef>",
        "#include <cstdint>",
        "",
        'extern "C" {',
    ]
    for fn in fn_decls:
        lines.append(f"void {fn}(void);")
    for addr in import_slot_addrs:
        lines.append(f"extern const void* bof3_slot_{addr:08X};")
    for slot in slot_decls:
        lines.append(f"extern const void* const {slot};")
    for mptr in mptr_decls:
        lines.append(f"extern void* const {mptr};")
    for dsz in dsz_decls:
        lines.append(f"extern const std::size_t {dsz};")
    for var in var_decls:
        lines.append(f"extern std::uint8_t {var}[];")
    lines += ["}", "", "namespace bof3::generated {", "", "namespace {", ""]
    lines += _emit_program_image_arrays(images_out, tramp_set)

    lines.append("const engine::ProgramImage kImages[] = {")
    for idx, img in enumerate(images_out):
        fns_ref = f"kImageFns{idx}" if img["funcs"] else "{}"
        binds_ref = f"kImageBinds{idx}" if img["bindings"] else "{}"
        mut_ref = f"kImageMut{idx}" if img["mutable_regions"] else "{}"
        layout = ", ".join(f"0x{v:08X}u" for v in img["layout"])
        lines.append(
            f'    {{"{img["name"]}", "{img["disc_id"]}", {fns_ref}, {binds_ref}, {mut_ref}, {layout}}},'
        )
    lines += [
        "};",
        "",
        "}",
        "",
        "extern const std::span<const engine::ProgramImage> kProgramImages{kImages};",
        "",
        "}",
    ]
    write_if_changed(out_path, "\n".join(lines) + "\n")
