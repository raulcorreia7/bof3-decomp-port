#!/usr/bin/env python3
"""Verify that bof3-chocolate links the faithful machine and zero enhancement-layer symbols."""

from __future__ import annotations

import argparse
import re
import subprocess
import sys
from pathlib import Path

REQUIRED_PATTERNS: tuple[tuple[str, re.Pattern[str]], ...] = (
    ("machine", re.compile(r"engine::Machine::(Create|RunVBlank)\b")),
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


def inspect_binary(binary: Path, nm_path: str) -> tuple[list[str], list[tuple[str, str]]]:
    proc = subprocess.run(
        [nm_path, "-C", "--defined-only", str(binary)],
        capture_output=True,
        text=True,
        check=True,
    )
    lines = proc.stdout.splitlines()
    missing: list[str] = []
    for label, pattern in REQUIRED_PATTERNS:
        if not any(pattern.search(line) for line in lines):
            missing.append(label)

    forbidden_hits: list[tuple[str, str]] = []
    for label, pattern in FORBIDDEN_PATTERNS:
        for line in lines:
            if pattern.search(line):
                forbidden_hits.append((label, line.strip()))
                break
    return missing, forbidden_hits


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--nm", default="nm")
    args = parser.parse_args(argv)

    if not args.binary.is_file():
        print(f"error: binary not found: {args.binary}", file=sys.stderr)
        return 1

    missing, hits = inspect_binary(args.binary, args.nm)
    if missing:
        print(f"FAIL: missing required faithful-core symbol group(s): {', '.join(missing)}")
    for label, sample in hits:
        print(f"FAIL: forbidden symbol group '{label}' linked into {args.binary.name}: {sample}")
    if missing or hits:
        return 1
    print(f"PASS: {args.binary.name} links faithful core only (0 forbidden symbol groups)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
