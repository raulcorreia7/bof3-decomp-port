import argparse
import json
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

CLANG_TIDY = ["uvx", "--quiet", "clang-tidy@20.1.0"]
PORT_FOLDERS = ("src", "tests")


def port_sources(build: Path, root: Path) -> list[str]:
    commands = json.loads((build / "compile_commands.json").read_text())
    roots = tuple(str(root / folder) + "/" for folder in PORT_FOLDERS)
    files = {str((Path(e["directory"]) / e["file"]).resolve()) for e in commands}
    return sorted(f for f in files if f.startswith(roots) and not f.endswith(".c"))


def tidy(build: Path, source: str) -> tuple[int, str]:
    result = subprocess.run(
        [*CLANG_TIDY, "-p", str(build), "--quiet", source], capture_output=True, text=True
    )
    return result.returncode, result.stdout


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--build", type=Path, default=Path("build/linux-i686"))
    parser.add_argument("--jobs", type=int, default=None)
    args = parser.parse_args()

    root = Path(__file__).resolve().parents[2]
    sources = port_sources(args.build.resolve(), root)
    with ThreadPoolExecutor(args.jobs) as pool:
        results = list(pool.map(lambda source: tidy(args.build, source), sources))

    failed = [output for status, output in results if status != 0]
    for output in failed:
        sys.stdout.write(output)
    print(f"lint: {len(sources)} files, {len(failed)} with findings")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
