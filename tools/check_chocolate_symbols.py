#!/usr/bin/env python3
"""Verify bof3-chocolate links faithful core only and stays within its source line budget."""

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

FORBIDDEN_PATTERNS: tuple[tuple[str, re.Pattern[str]], ...] = (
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
    ("engine_cheats", re.compile(r"engine::CCheats\b|\bBof3Cheat|\bBof3ApplyFastStory\b")),
    ("sim", re.compile(r"\bBof3Sim|sim::Bof3SimSetup\b")),
    ("save_codec", re.compile(r"\bBof3SaveSlotCodec\b|engine::(RunSaveCli|SetSaveSlotCodec)\b")),
    ("ui2d", re.compile(r"\bui2d::")),
    ("imgui", re.compile(r"\b(ImGui|ImDrawList|ImFont)\b")),
    ("stb", re.compile(r"\b(stbtt_|stbrp_)")),
    ("rewind_codec", re.compile(r"core::(RewindBuffer|DeltaCodec)\b|\bLZ4_")),
    ("toml", re.compile(r"\btoml::")),
)

SOURCE_SUFFIXES = {".cpp", ".h", ".c", ".cmake"}


def inspect_binary(binary: Path, nm_path: str) -> tuple[list[str], list[tuple[str, str]]]:
    proc = subprocess.run(
        [nm_path, "-C", "--defined-only", str(binary)],
        capture_output=True,
        text=True,
        check=True,
    )
    lines = proc.stdout.splitlines()
    missing = [
        label for label, pat in REQUIRED_PATTERNS if not any(pat.search(line) for line in lines)
    ]
    forbidden_hits: list[tuple[str, str]] = []
    for label, pattern in FORBIDDEN_PATTERNS:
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
    parser.add_argument("--source-dir", type=Path)
    parser.add_argument("--max-lines", type=int)
    args = parser.parse_args(argv)

    if not args.binary.is_file():
        print(f"error: binary not found: {args.binary}", file=sys.stderr)
        return 1

    failed = False
    missing, hits = inspect_binary(args.binary, args.nm)
    if missing:
        print(f"FAIL: missing required faithful-core symbol group(s): {', '.join(missing)}")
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
    print(
        f"PASS: {args.binary.name} links faithful core only (0 forbidden symbol groups){budget_msg}"
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
