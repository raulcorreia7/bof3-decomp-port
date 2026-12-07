import os
import re
import runpy
import shutil
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent / "gen"
DRIVE_PATH = re.compile(r"^[A-Za-z]:[\\/]")
COMMANDS = {
    "image": "the unit probe and the resident tables",
    "prefix": "namespace an overlay image",
    "dispatch": "program_images.cpp and overlays.ld",
    "layout": "disc_layout.cpp from the decomp's disc.toml",
    "psyz": "PsyZ source list",
    "lint": "clang-tidy over the port",
    "compare": "compare two VRAM dumps",
}


def posix_path(argument: str) -> str:
    """Return a Windows path argument as a POSIX one for an MSYS Python."""
    if os.name != "posix" or not DRIVE_PATH.match(argument):
        return argument
    cygpath = shutil.which("cygpath")
    if cygpath is None:
        return argument
    return subprocess.run(
        [cygpath, "-u", argument], capture_output=True, text=True, check=True
    ).stdout.strip()


def main() -> int:
    sys.argv = [sys.argv[0], *map(posix_path, sys.argv[1:])]
    if len(sys.argv) < 2 or sys.argv[1] not in COMMANDS:
        sys.stderr.write("usage: gen.py <command> [args]\n")
        for name, what in COMMANDS.items():
            sys.stderr.write(f"  {name:9} {what}\n")
        return 2
    script = HERE / f"{sys.argv[1]}.py"
    sys.path.insert(0, str(HERE))
    sys.argv = [str(script), *sys.argv[2:]]
    runpy.run_path(str(script), run_name="__main__")
    return 0


sys.exit(main())
