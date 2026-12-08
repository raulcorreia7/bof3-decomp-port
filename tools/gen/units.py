#!/usr/bin/env python3

from __future__ import annotations

import json
import sys
from pathlib import Path

_MANIFEST_CACHE: dict[Path, dict | None] = {}


def load_manifest(decomp: Path) -> dict | None:
    """Load exports/port_manifest.json when present in the decomp checkout."""
    key = decomp.resolve()
    if key in _MANIFEST_CACHE:
        return _MANIFEST_CACHE[key]
    path = key / "exports" / "port_manifest.json"
    data = json.loads(path.read_text()) if path.is_file() else None
    _MANIFEST_CACHE[key] = data
    return data


def load_units(decomp: Path) -> list[dict]:
    manifest = load_manifest(decomp)
    if manifest is None:
        sys.exit(f"{decomp}/exports/port_manifest.json not found")
    units: list[dict] = []
    for img in manifest.get("images", []):
        img_id = img["id"]
        for u in img.get("units", []):
            rel = u["key"]
            src = decomp / u["file"]
            includes = [(decomp / inc).as_posix() for inc in u.get("includes", [])]
            if not includes:
                includes = [
                    (decomp / "src").as_posix(),
                    (decomp / "include").as_posix(),
                    src.parent.as_posix(),
                ]
            units.append(
                {
                    "image": img_id,
                    "file": src.as_posix(),
                    "key": rel,
                    "includes": includes,
                }
            )
    return units


def emit_images(decomp: Path, folder: Path) -> None:
    manifest = load_manifest(decomp)
    if manifest is None:
        sys.exit(f"{decomp}/exports/port_manifest.json not found")
    folder.mkdir(parents=True, exist_ok=True)
    for img in manifest.get("images", []):
        img_id = img["id"]
        disc_id = img.get("disc_id", "")
        load_addr = int(img.get("load", 0))
        code = img.get("code") or [load_addr, load_addr]
        end_addr = int(code[1]) if len(code) >= 2 else load_addr
        lines = [f'IMAGE("{img_id}", "{disc_id}", 0x{load_addr:08X}, 0x{end_addr:08X})']
        for addr, size, name in img.get("funcs", []):
            lines.append(f'FUNC(0x{int(addr):08X}, 0x{int(size):X}, "{name}")')
        for row in img.get("data", []):
            lines.append(f'DATA(0x{int(row[0]):08X}, "{row[1]}")')
        for row in img.get("imports", []):
            lines.append(f'IMPORT(0x{int(row[0]):08X}, "{row[1]}")')
        out_path = folder / (img_id.replace("/", "+") + ".image.h")
        text = "\n".join(lines) + "\n"
        if not out_path.is_file() or out_path.read_text() != text:
            out_path.write_text(text)
