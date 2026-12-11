#!/usr/bin/env python3
"""Verify link boundaries for bof3-chocolate and feature-stripped (BOF3_FEATURES=none) bof3."""

from __future__ import annotations

import argparse
import re
import subprocess
import sys
from pathlib import Path

REQUIRED_PATTERNS: tuple[tuple[str, re.Pattern[str]], ...] = (
    ("machine", re.compile(r"machine::Machine::(Create|RunVBlank|RunGameTrampoline)\b")),
    ("game", re.compile(r"\bSYS_Main\b")),
    ("spu", re.compile(r"psx::Spu::")),
)

CHOCOLATE_FORBIDDEN_PATTERNS: tuple[tuple[str, re.Pattern[str]], ...] = (
    ("settings_table", re.compile(r"engine::(SettingsTable|ApplyVanillaSettings|ReadSettings)\b")),
    (
        "feature_registry",
        re.compile(
            r"engine::(CFeatureRegistry|CHudFeature|CRewindFeature|CFastForwardFeature|"
            r"CWidescreenFeature|CFastStoryFeature|CCrashBackupFeature|CCrashRecorderFeature|"
            r"CScreenshotFeature|CInputDisplayFeature)\b"
        ),
    ),
    ("overlay_ui", re.compile(r"engine::(OverlayController|SessionObserver|CSDLInput)\b")),
    (
        "engine_cheats",
        re.compile(
            r"engine::CCheats\b|\bBof3Cheat|\bBof3ApplyFastStory\b|\bBof3ApplyMessageSpeed\b"
        ),
    ),
    ("sim", re.compile(r"\bBof3Sim|sim::Bof3SimSetup\b")),
    ("save_codec", re.compile(r"\bBof3SaveSlotCodec\b|engine::(RunSaveCli|SetSaveSlotCodec)\b")),
    ("ui2d", re.compile(r"\bui2d::")),
    ("imgui", re.compile(r"\b(ImGui|ImDrawList|ImFont)\b")),
    ("stb", re.compile(r"\b(stbtt_|stbrp_)")),
    ("rewind_codec", re.compile(r"core::(RewindBuffer|DeltaCodec)\b|\bLZ4_")),
    (
        "post_filters",
        re.compile(
            r"frontend::RegisterPostFilters\b|\b(RunFxaaPass|TryRunCrtPass|RunSmaaPass|"
            r"RunPreScalePostPasses|TryRunFsr1Pass)\b"
        ),
    ),
    ("tex_upscale", re.compile(r"frontend::(UpscaleTextureRgba|RegisterTextureUpscaler)\b")),
    ("toml", re.compile(r"\btoml::")),
)

NONE_FEATURES_FORBIDDEN_PATTERNS: tuple[tuple[str, re.Pattern[str]], ...] = (
    (
        "game_cheats",
        re.compile(
            r"\bBof3Cheat|\bBof3ApplyFastStory\b|\bBof3ApplyMessageSpeed\b|\bBof3ReadPartyPos\b"
        ),
    ),
    (
        "engine_cheats",
        re.compile(r"engine::(CCheats|TurboConfirm|ClampCheatMultiplier|NextCheatMultiplier)\b"),
    ),
    (
        "rewind_codec",
        re.compile(r"engine::CRewindFeature\b|core::(RewindBuffer|DeltaCodec)\b|\bLZ4_"),
    ),
    (
        "post_filters",
        re.compile(
            r"frontend::RegisterPostFilters\b|\b(RunFxaaPass|TryRunCrtPass|RunSmaaPass|"
            r"RunPreScalePostPasses|TryRunFsr1Pass)\b"
        ),
    ),
    ("tex_upscale", re.compile(r"frontend::(UpscaleTextureRgba|RegisterTextureUpscaler)\b")),
    (
        "crash_recorder",
        re.compile(r"engine::(CCrashRecorderFeature|CCrashReporter|SymbolizeCrashBundle)\b"),
    ),
    (
        "feature_modules",
        re.compile(
            r"engine::(CHudFeature|CFastForwardFeature|CInputDisplayFeature|CScreenshotFeature|"
            r"CWidescreenFeature|CVideoFiltersFeature|CTextureScaleFeature|CAudioFiltersFeature|"
            r"CCrashBackupFeature|CFastStoryFeature|CBattleFastForwardFeature|CLogoSkipFeature|"
            r"CAutoSaveAreaFeature)\b"
        ),
    ),
)

SOURCE_SUFFIXES = {".cpp", ".h", ".c", ".cmake"}


NM_POSIX_LINE_RE = re.compile(
    r"^(?P<name>.*\S)\s+(?P<sym_type>[A-Za-z?])(?:\s+[0-9a-fA-F]+(?:\s+[0-9a-fA-F]+)?)?\s*$"
)


def _read_defined_symbols(binary: Path, nm_path: str) -> list[str]:
    proc = subprocess.run(
        [nm_path, "-C", "-P", str(binary)],
        capture_output=True,
        text=True,
        check=False,
    )
    if proc.returncode != 0:
        raw = subprocess.run(
            [nm_path, "-P", str(binary)],
            capture_output=True,
            text=True,
            check=True,
        ).stdout
        demangle = subprocess.run(
            ["c++filt"],
            input=raw,
            capture_output=True,
            text=True,
            check=False,
        )
        stdout = demangle.stdout if demangle.returncode == 0 else raw
    else:
        stdout = proc.stdout

    return _parse_defined_symbols(stdout)


def _normalize_symbol(name: str) -> str:
    # Mach-O (macOS) nm output prefixes every symbol with one underscore;
    # strip it so the patterns match the same names on every host.
    return name[1:] if name.startswith("_") else name


def _parse_defined_symbols(stdout: str) -> list[str]:
    defined: list[str] = []
    for line in stdout.splitlines():
        match = NM_POSIX_LINE_RE.match(line)
        if match is not None:
            if match.group("sym_type") in ("U", "u"):
                continue
            defined.append(_normalize_symbol(match.group("name")))
        elif line.strip():
            defined.append(_normalize_symbol(line.strip()))
    return defined


def inspect_binary(
    binary: Path, nm_path: str, mode: str
) -> tuple[list[str], list[tuple[str, str]]]:
    lines = _read_defined_symbols(binary, nm_path)
    missing = [
        label for label, pat in REQUIRED_PATTERNS if not any(pat.search(line) for line in lines)
    ]
    forbidden = (
        CHOCOLATE_FORBIDDEN_PATTERNS if mode == "chocolate" else NONE_FEATURES_FORBIDDEN_PATTERNS
    )
    forbidden_hits: list[tuple[str, str]] = []
    for label, pattern in forbidden:
        for line in lines:
            if pattern.search(line):
                forbidden_hits.append((label, line.strip()))
                break
    return missing, forbidden_hits


def count_source_lines(source_dir: Path) -> tuple[int, list[tuple[str, int]]]:
    breakdown: list[tuple[str, int]] = []
    total = 0
    for path in sorted(source_dir.rglob("*")):
        if path.is_file() and (path.suffix in SOURCE_SUFFIXES or path.name == "CMakeLists.txt"):
            n = sum(1 for _ in path.open("rb"))
            breakdown.append((path.relative_to(source_dir).as_posix(), n))
            total += n
    return total, breakdown


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--nm", default="nm")
    parser.add_argument("--mode", choices=("chocolate", "none"), default="chocolate")
    parser.add_argument("--source-dir", type=Path)
    parser.add_argument("--max-lines", type=int)
    args = parser.parse_args(argv)

    if not args.binary.is_file():
        print(f"error: binary not found: {args.binary}", file=sys.stderr)
        return 1

    failed = False
    missing, hits = inspect_binary(args.binary, args.nm, args.mode)
    if missing:
        print(f"FAIL: missing required core symbol group(s): {', '.join(missing)}")
        failed = True
    for label, sample in hits:
        print(f"FAIL: forbidden symbol group '{label}' linked into {args.binary.name}: {sample}")
        failed = True

    budget_msg = ""
    if args.source_dir is not None and args.max_lines is not None:
        total, breakdown = count_source_lines(args.source_dir)
        summary = ", ".join(f"{name}={n}" for name, n in breakdown)
        budget_msg = f"; {args.source_dir.name} = {total}/{args.max_lines} lines ({summary})"
        if total > args.max_lines:
            print(
                f"FAIL: {args.source_dir} exceeds line budget: {total} > {args.max_lines} ({summary})"
            )
            failed = True

    if failed:
        return 1
    print(f"PASS: {args.binary.name} ({args.mode}) has 0 forbidden symbol groups{budget_msg}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
