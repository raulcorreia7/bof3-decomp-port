#!/usr/bin/env python3
"""PsyZ build inputs read from PsyZ's own CMake file, so the port lists no PsyZ source twice.

tools/psyz.py sources third_party/psyz/psyz/CMakeLists.txt   # one common source per line
tools/psyz.py renames src/sdk/psyz_renames.txt out.txt [PREFIX]  # objcopy --redefine-syms file
tools/psyz.py rename-lib objcopy ar syms.txt libpsyz.a out.a   # a thin archive, renamed whole
"""

from __future__ import annotations

import re
import subprocess
import sys
import tempfile
from pathlib import Path


def sources(cmake: Path) -> list[str]:
    """The sources every host build of PsyZ compiles: the `set(PSYZ_SOURCES ...)` block."""
    block = re.search(r"set\(PSYZ_SOURCES\s*(.*?)\n\)", cmake.read_text(), re.S)
    if not block:
        sys.exit(f"psyz: no PSYZ_SOURCES block in {cmake}")
    return block[1].split()


def renames(src: Path, out: Path, prefix: str) -> None:
    rows = [line.split() for line in src.read_text().splitlines() if re.match(r"[A-Za-z_]", line)]
    text = "".join(f"{prefix}{a} {prefix}{b}\n" for a, b in rows)
    if not out.exists() or out.read_text() != text:
        out.write_text(text)


def rename_lib(objcopy: str, ar: str, syms: Path, lib: Path, out: Path) -> None:
    """Meson's archives are thin (objcopy cannot copy them): rename each member, make a full one."""
    members = subprocess.run([ar, "t", str(lib)], capture_output=True, text=True, check=True)
    with tempfile.TemporaryDirectory() as tmp:
        renamed = []
        for i, name in enumerate(members.stdout.split()):
            dest = Path(tmp) / f"{i:04d}_{Path(name).name}"
            subprocess.run(
                [objcopy, f"--redefine-syms={syms}", str(Path(name)), str(dest)], check=True
            )
            renamed.append(str(dest))
        out.unlink(missing_ok=True)
        subprocess.run([ar, "rcs", str(out), *renamed], check=True)


if __name__ == "__main__":
    if sys.argv[1] == "rename-lib":
        rename_lib(sys.argv[2], sys.argv[3], *map(Path, sys.argv[4:7]))
    elif sys.argv[1] == "sources":
        print("\n".join(sources(Path(sys.argv[2]))))
    else:
        renames(Path(sys.argv[2]), Path(sys.argv[3]), sys.argv[4] if len(sys.argv) > 4 else "")
