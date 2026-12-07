#!/usr/bin/env python3

from __future__ import annotations

import subprocess
import sys
from pathlib import Path


def load_units(decomp: Path) -> list[dict]:
    script = decomp / "tools" / "emit_units.py"
    run = subprocess.run([sys.executable, str(script)], capture_output=True, text=True, cwd=decomp)
    if run.returncode:
        sys.exit(f"{script}: {run.stderr.strip()}")
    units = []
    for row in run.stdout.splitlines():
        image, rel, _ = row.split("\t")
        src = decomp / rel
        units.append(
            {
                "image": image,
                "file": src.as_posix(),
                "key": rel,
                "includes": [
                    (decomp / "src").as_posix(),
                    (decomp / "include").as_posix(),
                    src.parent.as_posix(),
                ],
            }
        )
    return units


def emit_images(decomp: Path, folder: Path) -> None:
    script = decomp / "tools" / "emit_images.py"
    run = subprocess.run(
        [sys.executable, str(script), "--output-dir", str(folder)],
        capture_output=True,
        text=True,
        cwd=decomp,
    )
    if run.returncode:
        sys.exit(f"{script}: {run.stderr.strip()}")
