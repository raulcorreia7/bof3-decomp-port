#!/usr/bin/env python3
"""Native 64-bit codegen for resident BSS, overlay prefix headers, trampolines, and dispatch."""

from __future__ import annotations

import json
import re
from collections import defaultdict
from pathlib import Path

import images as image_headers

COMMENT_RE = re.compile(r"/\*.*?\*/", re.S)
INC_C_RE = re.compile(r'^\s*#\s*include\s*"([^"]+\.c)"', re.M)
# Match top-level function definitions (single-line or wrapped parameter list at col 0).
FN_DEF_RE = re.compile(
    r"^(?![ \t#}])([A-Za-z_][^\n;{}]*?\b([A-Za-z_][A-Za-z0-9_]*)\s*\([^;{}]*\)\s*\{)",
    re.M,
)
# Match top-level variable definitions at col 0 (including ALIGNED(N) / PACKED attributes).
VAR_DEF_RE = re.compile(
    r"^(?![ \t#}])([A-Za-z_][^\n;{}()]*?\b([A-Za-z_][A-Za-z0-9_]*)\s*(?:\[[^\]]*\]\s*)*(?:(?:ALIGNED|PACKED)\s*(?:\([^)]*\))?\s*)*(?:=|;))",
    re.M,
)
FN_PTR_VAR_RE = re.compile(
    r"^(?![ \t#}])([A-Za-z_][^\n;{}]*?\(\s*\*\s*([A-Za-z_][A-Za-z0-9_]*)\s*(?:\[[^\]]*\])?\s*\)\s*\([^)]*\)[^\n;{}]*(?:=|;))",
    re.M,
)
STATIC_FWD_RE = re.compile(r"^\s*static\s+[^;{}]*?\b([A-Za-z_][A-Za-z0-9_]*)\s*\(", re.M)
MACRO_FN_DEF_RE = re.compile(
    r"^\s*PLCHAR_DEFINE_CHECK_FACING_BLOCKED\s*\(\s*([A-Za-z_][A-Za-z0-9_]*)\s*\)", re.M
)
UNDEF_RE = re.compile(r"^\s*#\s*undef\s+([A-Za-z_][A-Za-z0-9_]*)", re.M)
STATIC_OR_EXTERN_RE = re.compile(
    r"\b(?:static|extern|typedef|return|if|else|for|while|switch|goto|case|default)\b"
)
EXTENDED_D_RE = re.compile(r"\b((?:[A-Z][A-Z0-9]*_)*D_([0-9A-F]{8})(?:_[A-Za-z0-9]+)?)\b")
PROTO_RE = re.compile(
    r"^\s*(?:extern\s+)?([A-Za-z_][A-Za-z0-9_*\s]+?)\b([A-Za-z_][A-Za-z0-9_]*)\s*\(([^;{}]*)\)\s*;",
    re.M,
)
D_ADDR_RE = re.compile(r"^D_([0-9A-F]{8})$")
FUNC_ADDR_RE = re.compile(r"^func_([0-9A-F]{8})$")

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
    (0x80143E68, 0x04, "g_GfxCurrentBuffer", "GfxFrame* g_GfxCurrentBuffer;"),
    (0x8014598C, 0x04, "g_GfxPrimCursor", "u8* g_GfxPrimCursor;"),
    (0x801459D0, 6 * 0x04, "g_GfxOTHeads", "u32* g_GfxOTHeads[GFX_LAYER_COUNT];"),
    (0x801459F4, 0x04, "g_SceneActorDefs", "u8* g_SceneActorDefs;"),
    (0x801459F8, 0x04, "g_SysSectorBuffer", "void* g_SysSectorBuffer;"),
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
    (0x80148208, 0x04, "g_ScriptWorkRecord", "Actor* g_ScriptWorkRecord;"),
    (0x80148210, 0x04, "g_ScriptState", "ScriptState* g_ScriptState;"),
    (0x80148214, 30 * 0x04, "g_AreaDrawActors", "Actor* g_AreaDrawActors[30];"),
    (0x8014828C, 40 * 0x04, "g_AreaGridActors", "sptr g_AreaGridActors[40];"),
    (0x80148330, 22 * 0x24, "g_UIPanelTasks", "MenuPanelTask g_UIPanelTasks[MENU_PANEL_COUNT];"),
    (0x80148648, 0x04, "g_UIPanelCurrent", "MenuPanelTask* g_UIPanelCurrent;"),
    (0x801490A0, 0x30, "g_UIMessageState", "MessageState g_UIMessageState;"),
    (0x8014931C, 0x0C, "g_AreaMap", "AreaMap g_AreaMap;"),
    # Battle overlay shared BSS globals
    (0x801EB4D8, 0x04, "g_BattleActorTurn", "BattleTurn* g_BattleActorTurn;"),
    (0x801EB4DC, 0x04, "D_801EB4DC", "void* D_801EB4DC;"),
    (0x801EB4E0, 0x04, "g_BattleEffectBattler", "PartyMember* g_BattleEffectBattler;"),
    (0x801EB4E8, 0x04, "g_BattleCurrentEnemy", "EnemyBattler* g_BattleCurrentEnemy;"),
    (0x801EB500, 16 * 0x118, "g_BattleEnemyBattlers", "EnemyBattler g_BattleEnemyBattlers[16];"),
    (0x801EC2E0, 0x04, "D_801EC2E0", "BattleEffect* D_801EC2E0;"),
    (0x801EC330, 32 * 0x78, "g_BattleEffects", "BattleEffect g_BattleEffects[32];"),
]

# Exact 64-bit sub-field alias mapping inside grown structs (verified by _Static_assert in resident_bss.c).
# Maps PS1 address -> (base_symbol, 64bit_offset)
GROWN_SUBFIELD_MAP: dict[int, tuple[str, int]] = {
    # ScratchPad (0x1F800000..0x1F800400) -> bof3_psx_scratchpad
    0x1F800000: ("bof3_psx_scratchpad", 0x00),
    0x1F800002: ("bof3_psx_scratchpad", 0x02),
    0x1F800004: ("bof3_psx_scratchpad", 0x04),
    0x1F800006: ("bof3_psx_scratchpad", 0x06),
    0x1F800008: ("bof3_psx_scratchpad", 0x08),
    0x1F80000A: ("bof3_psx_scratchpad", 0x0A),
    0x1F80000C: ("bof3_psx_scratchpad", 0x0C),
    0x1F80000E: ("bof3_psx_scratchpad", 0x0E),
    0x1F800010: ("bof3_psx_scratchpad", 0x10),
    0x1F800014: ("bof3_psx_scratchpad", 0x18),  # vectors[0]
    0x1F800016: ("bof3_psx_scratchpad", 0x1A),  # vectors[0].vy
    0x1F800018: ("bof3_psx_scratchpad", 0x1C),  # vectors[0].vz
    0x1F80001C: ("bof3_psx_scratchpad", 0x20),  # vectors[1]
    0x1F800024: ("bof3_psx_scratchpad", 0x28),  # vectors[2]
    0x1F80002C: ("bof3_psx_scratchpad", 0x30),  # vectors[3]
    0x1F800034: ("bof3_psx_scratchpad", 0x38),  # screen
    0x1F800038: ("bof3_psx_scratchpad", 0x3C),  # emit_extent
    0x1F80003A: ("bof3_psx_scratchpad", 0x3E),  # emit_mode
    0x1F800044: ("bof3_psx_scratchpad", 0x48),  # self
    # AreaCellPacketList[6] (sizeof=0x10, tail=0x08)
    0x80142CC0: ("g_AreaCellPacketLists", 0x00),
    0x80142CC4: ("g_AreaCellPacketLists", 0x08),
    # Thread[4] (sizeof=0x90, tail=0x58; 32-bit was sizeof=0x80, tail=0x48)
    0x80143B90: ("g_SysThreads", 0x00 + 0x58 + 0x08),  # slot 0 game_entry.state
    0x80143B92: ("g_SysThreads", 0x00 + 0x58 + 0x0A),  # slot 0 game_entry.substate
    0x80143BB0: ("g_SysThreads", 0x00 + 0x58 + 0x28),  # slot 0 game_entry.request
    0x80143BB1: ("g_SysThreads", 0x00 + 0x58 + 0x29),
    0x80143C10: ("g_SysThreads", 0x90 + 0x58 + 0x08),  # slot 1 title_screen.state
    0x80143C12: ("g_SysThreads", 0x90 + 0x58 + 0x0A),  # slot 1 title_screen.substate
    0x80143C20: ("g_SysThreads", 0x90 + 0x58 + 0x18),  # slot 1 title_screen.timer
    0x80143C22: ("g_SysThreads", 0x90 + 0x58 + 0x1A),  # banner_scroll
    0x80143C24: ("g_SysThreads", 0x90 + 0x58 + 0x1C),  # banner_alpha
    0x80143C26: ("g_SysThreads", 0x90 + 0x58 + 0x1E),  # primary_alpha
    0x80143C28: ("g_SysThreads", 0x90 + 0x58 + 0x20),  # secondary_alpha
    0x80143C30: ("g_SysThreads", 0x90 + 0x58 + 0x28),  # popup.pending
    0x80143C31: ("g_SysThreads", 0x90 + 0x58 + 0x29),  # popup.fade_phase
    0x80143C32: ("g_SysThreads", 0x90 + 0x58 + 0x2A),  # popup.choice_phase
    0x80143C33: ("g_SysThreads", 0x90 + 0x58 + 0x2B),  # popup.input_gate
    0x80143C40: ("g_SysThreads", 0x120 + 0x00),  # slot 2 state (g_UIWindowEffectBusy)
    0x80143C90: ("g_SysThreads", 0x120 + 0x58 + 0x08),  # slot 2 screen_effect.mode
    # GameState (g_Game at 0x80145E90, PartyMember sizeof=0x160)
    0x80145E90: ("g_Game", 0x000),
    0x80145E91: ("g_Game", 0x001),
    0x80145E92: ("g_Game", 0x002),
    0x80145E93: ("g_Game", 0x003),
    0x80145E94: ("g_Game", 0x004),
    0x80145E98: ("g_Game", 0x008),
    0x80145E9B: ("g_Game", 0x00B),
    0x80145EC4: ("g_Game", 0x034),  # members[0].pos.x
    0x80145EC8: ("g_Game", 0x038),  # members[0].pos.y
    0x80145F00: ("g_Game", 0x080),  # members[0].speed
    0x80145F04: ("g_Game", 0x084),  # members[0].chr
    0x80145FAC: ("g_Game", 0x12C),  # members[0].u.field.counter (0x128 + 4)
    0x80145FB8: ("g_Game", 0x140),  # members[0].u + 0x18 (field.step/mode)
    0x80145FBC: ("g_Game", 0x148),  # members[0].status
    0x80145FDB: ("g_Game", 0x160 + 0x00B),  # members[1].param
    0x8014611B: ("g_Game", 0x2C0 + 0x00B),  # members[2].param
    0x80146250: ("g_Game", 0x420),  # current
    0x80146254: ("g_Game", 0x428),  # party_size
    0x80146255: ("g_Game", 0x429),  # battle_order
    0x80146256: ("g_Game", 0x42A),  # unk_3C6
    0x80146258: ("g_Game", 0x42C),  # flags
    0x8014625A: ("g_Game", 0x42E),  # walk_flags
    0x8014625C: ("g_Game", 0x430),  # input
    0x80146260: ("g_Game", 0x434),  # gather.active
    0x80146261: ("g_Game", 0x435),  # gather.mode
    0x80146262: ("g_Game", 0x436),  # gather.member_index
    0x80146264: ("g_Game", 0x438),  # gather.origin_x
    0x80146266: ("g_Game", 0x43A),
    0x80146268: ("g_Game", 0x43C),  # gather.origin_y
    0x8014626A: ("g_Game", 0x43E),
    0x8014626C: ("g_Game", 0x440),  # pad_3DC
    0x8014626D: ("g_Game", 0x441),
    0x8014626E: ("g_Game", 0x442),
    0x8014626F: ("g_Game", 0x443),
    0x80146270: ("g_Game", 0x444),
    0x801462AA: ("g_Game", 0x47E),  # base_z high half
    # BattleState (g_Battle at 0x801462E0)
    0x8014637C: ("g_Battle", 0xA0),  # active_actor
    0x80146380: ("g_Battle", 0xA8),  # action
    0x80146384: ("g_Battle", 0xAC),  # target_selector
    0x8014638C: ("g_Battle", 0xB8),  # selected_actor
    0x80146394: ("g_Battle", 0xC4),  # target
    0x801463A0: ("g_Battle", 0xD0),  # target_record
    0x801463A4: ("g_Battle", 0xD8),  # choose_ending_hook
    0x801463A8: ("g_Battle", 0xE0),  # end_hook
    0x801463AC: ("g_Battle", 0xE8),  # boss_event_hook
    0x801463C0: ("g_Battle", 0x100),  # action_id
    0x801463C4: ("g_Battle", 0x104),  # genes
    0x801463C7: ("g_Battle", 0x107),  # gene_count
    0x801463C9: ("g_Battle", 0x109),  # dragon_form
    0x801463CE: ("g_Battle", 0x10E),  # action_lock
    0x801463D8: ("g_Battle", 0x118),  # pending_status
    # ActorPool (g_ActorPool at 0x80146888, Actor sizeof=0xA8, split.party=0x13B0)
    0x80146888: ("g_ActorPool", 0x0000),  # g_Actors
    0x80146900: ("g_ActorPool", 0x0088),  # move_mode
    0x80146904: ("g_ActorPool", 0x008C),  # message_id
    0x80146908: ("g_ActorPool", 0x0090),  # walk_dest_x
    0x8014690C: ("g_ActorPool", 0x0094),  # walk_dest_y
    0x80146910: ("g_ActorPool", 0x0098),  # best_dist_sq
    0x8014691C: ("g_ActorPool", 0x00A4),
    0x80147A58: ("g_ActorPool", 0x13B0),  # g_PartyActors
    0x80147A8C: ("g_ActorPool", 0x13B0 + 0x34),  # g_AreaFocus (party[0].pos.x)
    0x80147A90: ("g_ActorPool", 0x13B0 + 0x38),  # g_AreaFocusY (party[0].pos.y)
    # MenuPanelTask[22] (sizeof=0x28)
    0x80148334: ("g_UIPanelTasks", 0x04),
    0x8014833A: ("g_UIPanelTasks", 0x0A),
    0x801483C3: ("g_UIPanelTasks", 4 * 0x28 + 0x03),  # g_BattleMessageState
    # MessageState (g_UIMessageState at 0x801490A0)
    0x801490AC: ("g_UIMessageState", 0x10),  # entry
    0x801490B0: ("g_UIMessageState", 0x18),  # cursor
    0x801490B8: ("g_UIMessageState", 0x24),  # phase
    0x801490B9: ("g_UIMessageState", 0x25),  # index
    0x801490BA: ("g_UIMessageState", 0x26),  # pad_1A[0]
    0x801490BB: ("g_UIMessageState", 0x27),  # pad_1A[1]
    0x801490BC: ("g_UIMessageState", 0x28),  # g_UIMessageWindow
    0x801490C7: ("g_UIMessageState", 0x33),  # g_UIMessageChoice
    0x801490C8: ("g_UIMessageState", 0x34),  # scroll
    0x801490CA: ("g_UIMessageState", 0x36),
    0x801490CE: ("g_UIMessageState", 0x3A),  # panel_placement
    0x801490CF: ("g_UIMessageState", 0x3B),  # pad_2F
    # AreaMap (g_AreaMap at 0x8014931C)
    0x8014931C: ("g_AreaMap", 0x00),  # g_AreaCellCodes
    0x80149320: ("g_AreaMap", 0x08),  # tile_origin_x
    0x80149322: ("g_AreaMap", 0x0A),  # tile_origin_y
    0x80149324: ("g_AreaMap", 0x0C),  # grid_column
    0x80149326: ("g_AreaMap", 0x0E),  # grid_row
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


def scan_c_definitions(
    files: list[Path], sdk: set[str], decomp_src: Path | None = None
) -> tuple[set[str], set[str], set[str]]:
    """Return (defined_funcs, defined_vars, undef_syms) with external linkage in the given C files."""
    funcs: set[str] = set()
    vars_: set[str] = set()
    undefs: set[str] = set()
    src_root = decomp_src or (files[0].parent if files else Path("."))
    for f in files:
        raw = _read_with_inc_c(f, src_root, set())
        for m in UNDEF_RE.finditer(raw):
            undefs.add(m.group(1))
        txt = COMMENT_RE.sub(" ", raw)
        static_fwds = {m.group(1) for m in STATIC_FWD_RE.finditer(txt)}
        for m in MACRO_FN_DEF_RE.finditer(txt):
            name = m.group(1)
            if name not in sdk:
                funcs.add(name)
        for m in FN_DEF_RE.finditer(txt):
            head = m.group(1)
            name = m.group(2)
            prefix_part = head[: head.rfind(name)]
            if STATIC_OR_EXTERN_RE.search(prefix_part) or name in static_fwds:
                continue
            if name not in sdk:
                funcs.add(name)
        for rx in (VAR_DEF_RE, FN_PTR_VAR_RE):
            for m in rx.finditer(txt):
                head = m.group(1)
                name = m.group(2)
                prefix_part = head[: head.rfind(name)]
                if STATIC_OR_EXTERN_RE.search(prefix_part):
                    continue
                if name not in sdk and name not in funcs:
                    vars_.add(name)
    return funcs, vars_, undefs


def write_overlay_prefix_headers(
    units: list[dict],
    resident_images: set[str],
    gen_dir: Path,
    sdk: set[str],
    decomp_src: Path | None = None,
) -> dict[str, dict]:
    """Generate per-overlay preprocessor prefix headers and return overlay metadata."""
    ov_files: dict[str, list[Path]] = defaultdict(list)
    for u in units:
        img = u["image"]
        if img not in resident_images and img != "exe/logo":
            ov_files[img].append(Path(u["file"]))

    # First pass: scan every overlay's definitions so we can leave single-owner
    # cross-overlay data symbols unprefixed (e.g. battle/03 tables imported by bmagic).
    raw_defs: dict[str, tuple[set[str], set[str], set[str]]] = {}
    var_owners: dict[str, list[str]] = defaultdict(list)
    for img, files in sorted(ov_files.items()):
        funcs, vars_, undefs = scan_c_definitions(files, sdk, decomp_src)
        raw_defs[img] = (funcs, vars_, undefs)
        for v in vars_:
            var_owners[v].append(img)

    # Also check resident variable names so we never collide with resident
    res_files = [Path(u["file"]) for u in units if u["image"] in resident_images]
    res_funcs, res_vars, _ = scan_c_definitions(res_files, sdk, decomp_src)
    res_all = res_funcs | res_vars | {c for _, _, c, _ in GROWN_GLOBALS}

    # Keep single-owner overlay data unprefixed if it's NOT g_AreaLoad / D_801Fxxxx
    # (window-bound data) and doesn't collide with resident.
    unprefixed_vars = {
        v
        for v, owners in var_owners.items()
        if len(owners) == 1 and v not in res_all and v != "g_AreaLoad" and not D_ADDR_RE.match(v)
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
        all_defs = sorted(pref_funcs | prefixed_vars)
        lines = [f"/* Generated by tools/gen.py for {img}; never edit. */"]
        for name in all_defs:
            lines.append(f"#define {name} {pref}{name}")
        hdr = prefix_dir / f"{ov_name}.h"
        write_if_changed(hdr, "\n".join(lines) + "\n")
        meta[img] = {
            "prefix": pref,
            "header": hdr.as_posix(),
            "funcs": sorted(pref_funcs),
            "unprefixed_funcs": sorted(unpref_funcs),
            "vars": sorted(prefixed_vars),
            "unprefixed_vars": sorted(vars_ & unprefixed_vars),
        }
    return meta


def write_static_fn_wrappers(
    units: list[dict],
    res_set: set[str],
    gen_dir: Path,
    ov_meta: dict[str, dict],
    sdk: set[str],
    decomp_src: Path | None = None,
) -> dict[str, str]:
    """Generate thin .c wrappers for overlay TUs that define static functions listed in symbols."""
    img_dir = gen_dir / "images"
    wrap_dir = gen_dir / "static_wrappers"
    wrap_dir.mkdir(parents=True, exist_ok=True)
    file_overrides: dict[str, str] = {}

    wanted_by_img: dict[str, set[str]] = {}
    for img, info in ov_meta.items():
        h = image_headers.load(img_dir, img)
        ext = set(info["funcs"]) | set(info.get("unprefixed_funcs", []))
        wanted_by_img[img] = {n for _, _, n in h.funcs if n not in ext and n not in sdk}
        info["static_fn_slots"] = {}

    exported_by_img: dict[str, set[str]] = defaultdict(set)
    for idx, u in enumerate(units):
        img = u["image"]
        if img in res_set or img not in ov_meta:
            continue
        wanted = wanted_by_img.get(img)
        if not wanted:
            continue
        src_path = Path(u["file"])
        src_root = decomp_src or src_path.parent
        raw = _read_with_inc_c(src_path, src_root, set())
        txt = COMMENT_RE.sub(" ", raw)
        static_fwds = {m.group(1) for m in STATIC_FWD_RE.finditer(txt)}
        found_static: list[str] = []
        seen_local: set[str] = set()
        for m in FN_DEF_RE.finditer(txt):
            head = m.group(1)
            name = m.group(2)
            if name not in wanted or name in exported_by_img[img] or name in seen_local:
                continue
            prefix_part = head[: head.rfind(name)]
            if STATIC_OR_EXTERN_RE.search(prefix_part) or name in static_fwds:
                seen_local.add(name)
                found_static.append(name)
        if not found_static:
            continue
        pref = ov_meta[img]["prefix"]
        lines = [
            "/* Generated by tools/gen.py; never edit. Exports static overlay entry points. */",
            f'#include "{src_path.as_posix()}"',
        ]
        for fn in found_static:
            slot_sym = f"{pref}slot_{fn}"
            ov_meta[img]["static_fn_slots"][fn] = slot_sym
            exported_by_img[img].add(fn)
            lines.append(f"const void* const {slot_sym} = (const void*)&{fn};")
        wrap_path = wrap_dir / f"{pref}{idx}_{src_path.stem}.c"
        write_if_changed(wrap_path, "\n".join(lines) + "\n")
        file_overrides[u["file"]] = wrap_path.as_posix()

    return file_overrides


def _load_image_toml_data(
    decomp: Path,
    img_dir: Path,
    img: str,
    files: list[Path],
    resident_images: set[str],
    slus_extra: dict[str, int],
    decomp_src: Path,
) -> tuple[dict[str, int], image_headers.ImageHeader]:
    import tomllib

    toml_path = decomp / "config/symbols" / (img.replace("/", "+") + ".toml")
    toml_data: dict[str, int] = {}
    if toml_path.is_file():
        for tbl in tomllib.loads(toml_path.read_text()).values():
            if not isinstance(tbl, dict):
                continue
            for name, row in tbl.items():
                if isinstance(row, dict) and "addr" in row and row.get("type") != "func":
                    toml_data[name] = int(row["addr"])
    h = image_headers.load(img_dir, img)
    for a, n in h.data:
        toml_data.setdefault(n, a)
    if img == "exe/slus_004_22":
        for n, a in slus_extra.items():
            toml_data.setdefault(n, a)
    elif img not in resident_images:
        for f in files:
            raw_f = _read_with_inc_c(f, decomp_src, set())
            for m in re.finditer(r"\bD_([0-9A-Fa-f]{8})\b", raw_f):
                toml_data.setdefault(m.group(0), int(m.group(1), 16))
    return toml_data, h


def _collect_image_file_defs(
    files: list[Path], toml_data: dict[str, int], sdk: set[str], decomp_src: Path
) -> tuple[dict[Path, set[str]], list[tuple[int, str, Path]], set[str]]:
    file_defs: dict[Path, set[str]] = {}
    defined_addrs: list[tuple[int, str, Path]] = []
    all_defined: set[str] = set()
    for f in files:
        _, vdefs, _ = scan_c_definitions([f], sdk, decomp_src)
        raw = COMMENT_RE.sub(" ", _read_with_inc_c(f, decomp_src, set()))
        for m in VAR_DEF_RE.finditer(raw):
            head = m.group(1)
            vname = m.group(2)
            prefix_part = head[: head.rfind(vname)]
            if re.search(r"\b(?:extern|typedef)\b", prefix_part):
                continue
            if vname in toml_data:
                vdefs.add(vname)
        file_defs[f] = vdefs
        all_defined |= vdefs
        for vname in vdefs:
            if vname in toml_data:
                defined_addrs.append((toml_data[vname], vname, f))
    defined_addrs.sort()
    return file_defs, defined_addrs, all_defined


def _emit_file_sub_aliases(
    img: str,
    df: Path,
    aliases: list[tuple[str, str, int]],
    is_resident: bool,
    ov_pref_vars: set[str],
    ov_unpref: set[str],
    df_defs: set[str],
    emitted_sub_syms: set[str],
    alias_dir: Path,
    sym_prefix: str,
) -> str | None:
    ov_pref = "" if is_resident else overlay_prefix(img)
    lines = [f"/* Generated sub-field aliases for {df.name}; never edit. */"]
    emitted_any = False
    local_seen: set[str] = set()
    p = sym_prefix
    for sym, parent_name, off in aliases:
        is_local_static = False
        if is_resident:
            actual_parent = parent_name
        elif parent_name in ov_pref_vars:
            actual_parent = ov_pref + parent_name
        elif parent_name in ov_unpref:
            actual_parent = parent_name
        elif parent_name in df_defs:
            actual_parent = parent_name
            is_local_static = True
        else:
            continue
        rhs = f"{p}{actual_parent}" if off == 0 else f"{p}{actual_parent} + 0x{off:X}"
        if is_local_static:
            if sym in local_seen:
                continue
            local_seen.add(sym)
            emitted_any = True
            lines.append(f'__asm__(".set {p}{sym}, {rhs}\\n");')
            continue
        if sym in emitted_sub_syms:
            continue
        emitted_sub_syms.add(sym)
        emitted_any = True
        lines.append(f'__asm__(".globl {p}{sym}\\n.set {p}{sym}, {rhs}\\n");')
    if not emitted_any:
        return None
    hdr = alias_dir / (img.replace("/", "_") + "_" + df.stem + ".h")
    write_if_changed(hdr, "\n".join(lines) + "\n")
    return hdr.as_posix()


def _match_sub_aliases(
    img: str,
    toml_data: dict[str, int],
    defined_addrs: list[tuple[int, str, Path]],
    skip_syms: set[str],
) -> dict[Path, list[tuple[str, str, int]]]:
    per_file: dict[Path, list[tuple[str, str, int]]] = defaultdict(list)
    lo_bound = defined_addrs[0][0]
    hi_bound = defined_addrs[-1][0] + 0x4000
    for sym, addr in sorted(toml_data.items()):
        if sym in skip_syms or FUNC_ADDR_RE.match(sym) or not (lo_bound <= addr < hi_bound):
            continue
        parent = None
        for da, dname, df in defined_addrs:
            if da <= addr:
                parent = (da, dname, df)
            else:
                break
        if parent is None:
            continue
        da, dname, df = parent
        off = addr - da
        if off > 0x2000 or (
            img == "exe/slus_004_22" and (addr >= 0x80183B78 or dname == "g_AreaLoads")
        ):
            continue
        per_file[df].append((sym, dname, off))
    return per_file


def _scan_window_slot_syms(decomp: Path) -> dict[str, int]:
    slots: dict[str, int] = {}
    for rel in ("src/engine/slus/actor_owner_run_data_2.c", "src/engine/game/00/data.c"):
        for m in re.finditer(
            r"\bD_(801[CEFD][0-9A-F]{4})\b", (decomp / rel).read_text(errors="replace")
        ):
            addr = int(m[1], 16)
            if addr >= 0x801CE400:
                slots[m[0]] = addr
    return slots


def write_sub_alias_headers(
    decomp: Path,
    units: list[dict],
    resident_images: set[str],
    gen_dir: Path,
    sdk: set[str],
    sym_prefix: str = "",
) -> dict[str, str]:
    """Emit same-TU __asm__ .set alias headers for .rodata/.data sub-field symbols in resident & overlays."""
    img_dir = gen_dir / "images"
    decomp_src = decomp / "src"
    alias_dir = gen_dir / "sub_aliases"
    alias_dir.mkdir(parents=True, exist_ok=True)

    by_image: dict[str, list[Path]] = defaultdict(list)
    for u in units:
        by_image[u["image"]].append(Path(u["file"]))

    spelled_d, _ = _scan_spelled_symbols(decomp)
    all_toml_data = _load_all_toml_data_addrs(decomp)
    slus_extra = {
        n: a for n, a in (spelled_d | all_toml_data).items() if 0x8017F44C <= a < 0x80183B78
    }
    ov_meta_path = gen_dir / "ov_meta.json"
    all_ov_meta = json.loads(ov_meta_path.read_text()) if ov_meta_path.is_file() else {}
    skip_global = (
        sdk
        | {c for _, _, c, _ in GROWN_GLOBALS}
        | {v for info in all_ov_meta.values() for v in info.get("unprefixed_vars", [])}
        | {f for info in all_ov_meta.values() for f in info.get("unprefixed_funcs", [])}
        | {f for info in all_ov_meta.values() for f in info.get("funcs", [])}
        | set(_scan_window_slot_syms(decomp))
    )

    unit_headers: dict[str, str] = {}
    emitted_sub_syms: set[str] = set()
    for img, files in sorted(by_image.items()):
        toml_data, h = _load_image_toml_data(
            decomp, img_dir, img, files, resident_images, slus_extra, decomp_src
        )
        file_defs, defined_addrs, all_defined = _collect_image_file_defs(
            files, toml_data, sdk, decomp_src
        )
        if not defined_addrs:
            continue
        per_file_aliases = _match_sub_aliases(
            img, toml_data, defined_addrs, all_defined | skip_global | {n for _, _, n in h.funcs}
        )
        ov_info = {} if img in resident_images else all_ov_meta.get(img, {})
        for df, aliases in per_file_aliases.items():
            hdr = _emit_file_sub_aliases(
                img,
                df,
                aliases,
                img in resident_images,
                set(ov_info.get("vars", [])),
                set(ov_info.get("unprefixed_vars", [])),
                file_defs.get(df, set()),
                emitted_sub_syms,
                alias_dir,
                sym_prefix,
            )
            if hdr is not None:
                unit_headers[df.as_posix()] = hdr

    write_if_changed(gen_dir / "sub_alias_syms.json", json.dumps(sorted(emitted_sub_syms)) + "\n")
    return unit_headers


def collect_prototypes(decomp: Path) -> dict[str, tuple[str, str]]:
    """Collect function prototypes from decomp headers: name -> (ret_type, params)."""
    protos: dict[str, tuple[str, str]] = {}
    for root_dir in (decomp / "include", decomp / "src/engine", decomp / "src/overlays"):
        if not root_dir.is_dir():
            continue
        for p in sorted(root_dir.rglob("*.h")):
            txt = p.read_text(errors="replace")
            for m in PROTO_RE.finditer(txt):
                ret = " ".join(m.group(1).split())
                name = m.group(2)
                params = " ".join(m.group(3).split()) or "void"
                if name not in protos or (
                    protos[name] == ("void", "void") and (ret, params) != ("void", "void")
                ):
                    protos[name] = (ret, params)
    return protos


def _resolve_bss_target(addr: int) -> tuple[str, int] | None:
    """Map a PS1 BSS/arena address to (base_symbol, offset)."""
    if addr in GROWN_SUBFIELD_MAP:
        return GROWN_SUBFIELD_MAP[addr]
    # Check if addr falls inside BattleState before 0x8014637C (all offsets < 0x9C are identical!)
    if 0x801462E0 <= addr < 0x8014637C:
        return ("g_Battle", addr - 0x801462E0)
    # Check if addr falls inside MessageState before 0x801490AC (offsets < 0x0C are identical!)
    if 0x801490A0 <= addr < 0x801490AC:
        return ("g_UIMessageState", addr - 0x801490A0)
    # Check if addr falls inside ScratchPad 0x1F800000..0x1F800400
    if 0x1F800000 <= addr < 0x1F800400:
        off = addr - 0x1F800000
        if off >= 0x48:
            return ("bof3_psx_scratchpad", off + 8)
        if off >= 0x14:
            return ("bof3_psx_scratchpad", off + 4)
        return ("bof3_psx_scratchpad", off)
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


def _scan_spelled_symbols(decomp: Path) -> tuple[dict[str, int], dict[str, int]]:
    """Find all D_xxxxxxxx (including prefixed/suffixed forms) and func_xxxxxxxx names in decomp."""
    d_syms: dict[str, int] = {}
    f_syms: dict[str, int] = {}
    f_re = re.compile(r"\bfunc_([0-9A-F]{8})\b")
    for root_dir in (decomp / "src", decomp / "include"):
        for p in root_dir.rglob("*"):
            if p.suffix not in (".c", ".h"):
                continue
            txt = p.read_text(errors="replace")
            for m in EXTENDED_D_RE.finditer(txt):
                d_syms[m[1]] = int(m[2], 16)
            for m in f_re.finditer(txt):
                f_syms[m[0]] = int(m[1], 16)
    return d_syms, f_syms


def _load_all_toml_data_addrs(decomp: Path) -> dict[str, int]:
    """Load all non-func symbol addresses from config/symbols/*.toml."""
    import tomllib

    out: dict[str, int] = {}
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
    out_path: Path, alias_entries: list[tuple[str, str, int]], sym_prefix: str
) -> None:
    lines = [
        "/* Generated by tools/gen.py; never edit. Native 64-bit resident BSS definitions. */",
        "#include <stddef.h>",
        "#include <stdint.h>",
        "#include <string.h>",
        '#include "common.h"',
        '#include "area/area.h"',
        '#include "area/map.h"',
        '#include "battle/records.h"',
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
        "/* Verify wire-format POD structs remain PS1-exact on 64-bit. */",
        "DECOMP_STATIC_ASSERT(pod_SaveData, sizeof(SaveData) == 0x10B0);",
        "DECOMP_STATIC_ASSERT(pod_GfxFrame, sizeof(GfxFrame) == 0x90);",
        "DECOMP_STATIC_ASSERT(pod_EMIStream, sizeof(EMIStream) == 0x50);",
        "DECOMP_STATIC_ASSERT(pod_POLY_FT4, sizeof(POLY_FT4) == 0x28);",
        "",
        "/* Verify 64-bit offsets used by resident BSS aliases. */",
        "DECOMP_STATIC_ASSERT(off_ScratchPad_vectors, DECOMP_OFFSETOF(ScratchPad, vectors) == 0x18);",
        "DECOMP_STATIC_ASSERT(off_ScratchPad_screen, DECOMP_OFFSETOF(ScratchPad, screen) == 0x38);",
        "DECOMP_STATIC_ASSERT(off_ScratchPad_self, DECOMP_OFFSETOF(ScratchPad, self) == 0x48);",
        "DECOMP_STATIC_ASSERT(off_AreaCellPacketList_tail, DECOMP_OFFSETOF(AreaCellPacketList, tail) == 0x08);",
        "DECOMP_STATIC_ASSERT(off_Thread_size, sizeof(Thread) == 0x90);",
        "DECOMP_STATIC_ASSERT(off_Thread_tail, DECOMP_OFFSETOF(Thread, tail) == 0x58);",
        "DECOMP_STATIC_ASSERT(off_PartyMember_size, sizeof(PartyMember) == 0x160);",
        "DECOMP_STATIC_ASSERT(off_PartyMember_speed, DECOMP_OFFSETOF(PartyMember, speed) == 0x80);",
        "DECOMP_STATIC_ASSERT(off_PartyMember_chr, DECOMP_OFFSETOF(PartyMember, chr) == 0x84);",
        "DECOMP_STATIC_ASSERT(off_PartyMember_u, DECOMP_OFFSETOF(PartyMember, u) == 0x128);",
        "DECOMP_STATIC_ASSERT(off_PartyMember_status, DECOMP_OFFSETOF(PartyMember, status) == 0x148);",
        "DECOMP_STATIC_ASSERT(off_GameState_current, DECOMP_OFFSETOF(GameState, current) == 0x420);",
        "DECOMP_STATIC_ASSERT(off_GameState_party_size, DECOMP_OFFSETOF(GameState, party_size) == 0x428);",
        "DECOMP_STATIC_ASSERT(off_GameState_flags, DECOMP_OFFSETOF(GameState, flags) == 0x42C);",
        "DECOMP_STATIC_ASSERT(off_GameState_walk_flags, DECOMP_OFFSETOF(GameState, walk_flags) == 0x42E);",
        "DECOMP_STATIC_ASSERT(off_GameState_gather, DECOMP_OFFSETOF(GameState, gather) == 0x434);",
        "DECOMP_STATIC_ASSERT(off_GameState_base_z, DECOMP_OFFSETOF(GameState, base_z) == 0x47C);",
        "DECOMP_STATIC_ASSERT(off_BattleState_active_actor, DECOMP_OFFSETOF(BattleState, active_actor) == 0xA0);",
        "DECOMP_STATIC_ASSERT(off_BattleState_selected_actor, DECOMP_OFFSETOF(BattleState, selected_actor) == 0xB8);",
        "DECOMP_STATIC_ASSERT(off_BattleState_choose_ending, DECOMP_OFFSETOF(BattleState, choose_ending_hook) == 0xD8);",
        "DECOMP_STATIC_ASSERT(off_BattleState_action_id, DECOMP_OFFSETOF(BattleState, action_id) == 0x100);",
        "DECOMP_STATIC_ASSERT(off_Actor_size, sizeof(Actor) == 0xA8);",
        "DECOMP_STATIC_ASSERT(off_Actor_move_mode, DECOMP_OFFSETOF(Actor, move_mode) == 0x88);",
        "DECOMP_STATIC_ASSERT(off_Actor_walk_dest_x, DECOMP_OFFSETOF(Actor, walk_dest_x) == 0x90);",
        "DECOMP_STATIC_ASSERT(off_ActorPool_party, DECOMP_OFFSETOF(ActorPool, split.party) == 0x13B0);",
        "DECOMP_STATIC_ASSERT(off_MenuPanelTask_size, sizeof(MenuPanelTask) == 0x28);",
        "DECOMP_STATIC_ASSERT(off_MessageState_entry, DECOMP_OFFSETOF(MessageState, entry) == 0x10);",
        "DECOMP_STATIC_ASSERT(off_MessageState_phase, DECOMP_OFFSETOF(MessageState, phase) == 0x24);",
        "DECOMP_STATIC_ASSERT(off_MessageState_scroll, DECOMP_OFFSETOF(MessageState, scroll) == 0x34);",
        "DECOMP_STATIC_ASSERT(off_MessageState_placement, DECOMP_OFFSETOF(MessageState, panel_placement) == 0x3A);",
        "DECOMP_STATIC_ASSERT(off_AreaMap_tile_origin_x, DECOMP_OFFSETOF(AreaMap, tile_origin_x) == 0x08);",
        "",
        "uint8_t D_80150000;",
        "uint8_t D_8016432C;",
        "",
        "/* Portable arena and scratchpad backing slabs bound to psx::DefaultArenas(). */",
        "uint8_t bof3_psx_arenas[0x130000] __attribute__((aligned(16)));",
        "uint8_t bof3_psx_scratchpad[0x410] __attribute__((aligned(16)));",
        "",
        "/* Contiguous pure-POD BSS slabs (exact PS1 byte offsets preserved). */",
        "uint8_t bof3_slus_bss_1[0x9C00] __attribute__((aligned(16)));",
        "uint8_t bof3_slus_bss_2[0x11C88] __attribute__((aligned(16)));",
        "uint8_t bof3_game_bss[0x38C00] __attribute__((aligned(16)));",
        "uint8_t bof3_overlay_bss[0x30C00] __attribute__((aligned(16)));",
        "",
        "/* Pointer-bearing and grown-struct resident/battle BSS globals. */",
    ]
    for _, _, _, decl in GROWN_GLOBALS:
        lines.append(decl)

    lines += [
        "",
        "typedef struct Bof3StateRegion {",
        "    void* ptr;",
        "    size_t size;",
        "} Bof3StateRegion;",
        "",
        "const Bof3StateRegion bof3_resident_bss_regions[] = {",
        "    {bof3_slus_bss_1, sizeof(bof3_slus_bss_1)},",
        "    {bof3_slus_bss_2, sizeof(bof3_slus_bss_2)},",
        "    {bof3_game_bss, sizeof(bof3_game_bss)},",
        "    {bof3_overlay_bss, sizeof(bof3_overlay_bss)},",
    ]
    for _, _, cname, _ in GROWN_GLOBALS:
        lines.append(f"    {{&{cname}, sizeof({cname})}},")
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
        "/* Same-TU symbol aliases for resident BSS, arenas, scratchpad, and grown-struct subfields. */",
    ]
    p = sym_prefix
    for sym, base, offset in alias_entries:
        if offset == 0:
            lines.append(f'__asm__(".globl {p}{sym}\\n.set {p}{sym}, {p}{base}\\n");')
        else:
            lines.append(
                f'__asm__(".globl {p}{sym}\\n.set {p}{sym}, {p}{base} + 0x{offset:X}\\n");'
            )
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

    lines = [
        f"{ret} {name}({sig_params}) {{",
        f"    typedef {ret} (*Fn)({fn_params});",
        f"    const void* target = bof3_resolve_fn(0x{addr:08X}u);",
    ]
    if ret == "void":
        lines.append(f"    if (target != (const void*)0) {{ ((Fn)target)({call_args}); }}")
    else:
        lines.append(f"    return target != (const void*)0 ? ((Fn)target)({call_args}) : ({ret})0;")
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
) -> dict[str, int]:
    win_lines = [
        "/* Generated by tools/gen.py; never edit. Mutable overlay window data slots. */",
        "#include <stdint.h>",
        '#include "common.h"',
        '#include "area/map.h"',
        "",
    ]
    for name in sorted(window_slot_syms):
        if name not in res_defined and name not in grown_names and name not in ov_unprefixed_vars:
            win_lines.append(f"uint8_t {name}[0x200] __attribute__((aligned(16)));")
    write_if_changed(gen_dir / "overlay_windows.c", "\n".join(win_lines) + "\n")

    tramp_exclude = (
        res_defined
        | sdk
        | grown_names
        | ov_unprefixed_vars
        | ov_unprefixed_funcs
        | {"__main", "SetInitPadFlag", "PAD_init"}
    )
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

    protos = collect_prototypes(decomp)
    tramp_lines = [
        "/* Generated by tools/gen.py; never edit. Portable 64-bit overlay call trampolines. */",
        '#include "common.h"',
        '#include "game/state.h"',
        '#include "menu/panel.h"',
        '#include "sys/actor.h"',
        "",
    ]
    for name in sorted(tramp_syms):
        ret, params = protos.get(name, ("void", "void"))
        if not _types_known(ret, params):
            ret, params = "void", "void"
        tramp_lines += _emit_trampoline(name, tramp_syms[name], ret, params)
    write_if_changed(gen_dir / "overlay_trampolines.c", "\n".join(tramp_lines) + "\n")
    return tramp_syms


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
    res_def_funcs, res_def_vars, _ = scan_c_definitions(res_c_files, sdk, decomp / "src")
    res_defined = res_def_funcs | res_def_vars
    ov_unprefixed_vars = {v for info in ov_meta.values() for v in info.get("unprefixed_vars", [])}
    ov_unprefixed_funcs = {f for info in ov_meta.values() for f in info.get("unprefixed_funcs", [])}
    grown_names = {cname for _, _, cname, _ in GROWN_GLOBALS}

    res_data_addrs, res_func_addrs, ov_func_by_name, ov_var_by_name, ov_all_imports = (
        _collect_symbol_maps(img_dir, resident_images, ov_meta, sdk)
    )
    spelled_d, spelled_f = _scan_spelled_symbols(decomp)
    window_slot_syms = _scan_window_slot_syms(decomp)

    tramp_syms = _emit_overlay_windows_and_trampolines(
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
    alias_entries: list[tuple[str, str, int]] = []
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
            target = _resolve_bss_target(addr)
            if target is not None:
                emitted_aliases.add(name)
                alias_entries.append((name, target[0], target[1]))

    add_aliases(res_data_addrs)
    add_aliases(ov_all_imports)
    add_aliases(spelled_d)
    add_aliases(_load_all_toml_data_addrs(decomp))
    add_aliases(
        {
            "g_ScratchPad": 0x1F800000,
            "g_ScratchPadVectors": 0x1F800014,
            "g_ScratchPadVectorHalves": 0x1F800014,
            "g_Self": 0x1F800044,
        }
    )

    _emit_resident_bss_c(gen_dir / "resident_bss.c", alias_entries, sym_prefix)
    _emit_program_images_cpp(
        gen_dir / "program_images.cpp",
        img_dir,
        resident_images,
        res_def_funcs,
        ov_meta,
        window_slot_syms,
        sdk,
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
}


def _types_known(ret: str, params: str) -> bool:
    for part in [ret] + [p.strip() for p in params.split(",") if p.strip()]:
        tokens = re.findall(r"[A-Za-z_][A-Za-z0-9_]*", part)
        if not tokens:
            continue
        ty = tokens[1] if tokens[0] in ("const", "volatile") and len(tokens) > 1 else tokens[0]
        if ty not in _SAFE_TYPES:
            return False
    return True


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
        layout = (h.load, 0, begin, end) if im.startswith("emi/") else (0, 0, 0, 0)
        images_out.append(
            {"name": im, "disc_id": h.disc_id, "funcs": fns, "bindings": [], "layout": layout}
        )

    for im, info in sorted(ov_meta.items()):
        h = image_headers.load(img_dir, im)
        pref = info["prefix"]
        def_funcs = set(info["funcs"])
        unpref_funcs = set(info.get("unprefixed_funcs", []))
        static_slots: dict[str, str] = info.get("static_fn_slots", {})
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
        bindings = [
            (addr_to_win_slot[a], pref + n, 0x88 if n == "g_AreaLoad" else 0x100)
            for a, n in sorted(h.data)
            if n in def_vars and a in addr_to_win_slot
        ]
        begin, end = h.code
        images_out.append(
            {
                "name": im,
                "disc_id": h.disc_id,
                "funcs": fns,
                "bindings": bindings,
                "layout": (h.load, 0, begin, end),
            }
        )
    return images_out


def _emit_program_images_cpp(
    out_path: Path,
    img_dir: Path,
    resident_images: list[str],
    res_def_funcs: set[str],
    ov_meta: dict[str, dict],
    window_slot_syms: dict[str, int],
    sdk: set[str],
) -> None:
    addr_to_win_slot = {addr: name for name, addr in window_slot_syms.items()}
    images_out = _collect_program_image_entries(
        img_dir, resident_images, res_def_funcs, ov_meta, addr_to_win_slot, sdk
    )

    fn_decls = sorted({sym for img in images_out for _, _, _, sym, _ in img["funcs"] if sym})
    slot_decls = sorted({slot for img in images_out for _, _, _, _, slot in img["funcs"] if slot})
    var_decls = sorted(
        {sym for img in images_out for dest, src, _ in img["bindings"] for sym in (dest, src)}
    )

    lines = [
        "// Generated by tools/gen.py; never edit.",
        '#include "engine/images.h"',
        "",
        "#include <cstdint>",
        "",
        'extern "C" {',
    ]
    for fn in fn_decls:
        lines.append(f"void {fn}(void);")
    for slot in slot_decls:
        lines.append(f"extern const void* const {slot};")
    for var in var_decls:
        lines.append(f"extern std::uint8_t {var}[];")
    lines += ["}", "", "namespace bof3::generated {", "", "namespace {", ""]

    for idx, img in enumerate(images_out):
        if img["funcs"]:
            lines.append(f"const engine::ImageFunction kImageFns{idx}[] = {{  // {img['name']}")
            for addr, size, name, sym, slot in img["funcs"]:
                if sym is not None:
                    lines.append(
                        f'    {{0x{addr:08X}u, 0x{size:X}u, "{name}", '
                        f"reinterpret_cast<const void*>(&{sym}), nullptr}},"
                    )
                else:
                    lines.append(f'    {{0x{addr:08X}u, 0x{size:X}u, "{name}", nullptr, &{slot}}},')
            lines += ["};", ""]
        if img["bindings"]:
            lines.append(f"const engine::OverlayDataBinding kImageBinds{idx}[] = {{")
            for dest, src, sz in img["bindings"]:
                lines.append(f"    {{{dest}, {src}, 0x{sz:X}u}},")
            lines += ["};", ""]

    lines.append("const engine::ProgramImage kImages[] = {")
    for idx, img in enumerate(images_out):
        fns_ref = f"kImageFns{idx}" if img["funcs"] else "{}"
        binds_ref = f"kImageBinds{idx}" if img["bindings"] else "{}"
        layout = ", ".join(f"0x{v:08X}u" for v in img["layout"])
        lines.append(
            f'    {{"{img["name"]}", "{img["disc_id"]}", {fns_ref}, {binds_ref}, {layout}}},'
        )
    lines += [
        "};",
        "",
        "}  // namespace",
        "",
        "extern const std::span<const engine::ProgramImage> kProgramImages{kImages};",
        "",
        "}  // namespace bof3::generated",
    ]
    write_if_changed(out_path, "\n".join(lines) + "\n")
