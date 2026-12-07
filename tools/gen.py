import runpy
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent / "gen"
COMMANDS = {
    "image": "the unit probe and the resident tables",
    "prefix": "namespace an overlay image",
    "dispatch": "program_images.cpp and overlays.ld",
    "layout": "disc_layout.cpp from the decomp's disc.toml",
    "psyz": "PsyZ source list and renamed library",
    "shims": "rewrite src/game/unit_fixes.toml",
    "survey": "decomp surveys (hazards, fixes, bounds)",
    "hacks": "write the hack table of docs/status.md",
    "lint": "clang-tidy over the port",
    "compare": "compare two VRAM dumps",
    "strip": "zero the code of an extracted disc",
}


def main() -> int:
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
