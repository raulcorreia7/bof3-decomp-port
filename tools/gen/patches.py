from __future__ import annotations

import re
import shutil
import subprocess
import sys
from pathlib import Path

TARGET = re.compile(r"^\+\+\+ b/(\S+)", re.M)


def apply(decomp: Path, patch_dir: Path, out_dir: Path) -> dict[str, str]:
    patched: dict[str, str] = {}
    if out_dir.exists():
        shutil.rmtree(out_dir)
    for patch in sorted(patch_dir.glob("*.patch")):
        for rel in TARGET.findall(patch.read_text()):
            copy = out_dir / rel
            if not copy.exists():
                copy.parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(decomp / rel, copy)
            patched[str(decomp / rel)] = str(copy)
        result = subprocess.run(
            [
                "patch",
                "-p1",
                "--batch",
                "--forward",
                "--silent",
                "-d",
                str(out_dir),
                "-i",
                str(patch),
            ],
            capture_output=True,
            text=True,
        )
        if result.returncode != 0:
            sys.exit(
                f"patches: {patch.name} no longer applies to {decomp}; the decomp moved: drop or "
                f"redo it\n{result.stdout}{result.stderr}"
            )
    return patched


def redirect(units: list[dict], patched: dict[str, str], out_dir: Path) -> None:
    shadows = [str(out_dir / "src"), str(out_dir / "include")]
    headers = any(not original.endswith(".c") for original in patched)
    for u in units:
        copy = patched.get(u["file"])
        if copy:
            u["compile"] = copy
            u["includes"] = [str(Path(u["file"]).parent), *u["includes"]]
        if headers:
            u["includes"] = [*shadows, *u["includes"]]
