#!/usr/bin/env python3
"""Run clang-tidy across all C++ port and test translation units in a build directory."""

from __future__ import annotations

import argparse
import json
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
from typing import Any

ROOT = Path(__file__).resolve().parent.parent
CLANG_TIDY: tuple[str, ...] = ("uvx", "--quiet", "clang-tidy@20.1.0")


def run_lint(build: Path, jobs: int | None = None) -> int:
    resolved = build.resolve()
    commands: list[dict[str, Any]] = json.loads((resolved / "compile_commands.json").read_text())
    roots = tuple(str(ROOT / folder) + "/" for folder in ("src", "tests"))
    sources = sorted(
        {
            str((Path(e["directory"]) / e["file"]).resolve())
            for e in commands
            if str((Path(e["directory"]) / e["file"]).resolve()).startswith(roots)
            and not e["file"].endswith(".c")
        }
    )

    def tidy(source: str) -> tuple[int, str]:
        res = subprocess.run(
            [*CLANG_TIDY, "-p", str(resolved), "--extra-arg=-Wno-ignored-gch", "--quiet", source],
            capture_output=True,
            text=True,
        )
        return res.returncode, res.stdout + res.stderr

    with ThreadPoolExecutor(jobs) as pool:
        results = list(pool.map(tidy, sources))
    failed = [out for rc, out in results if rc != 0]
    for out in failed:
        sys.stdout.write(out)
    print(f"lint: {len(sources)} files, {len(failed)} with findings")
    return 1 if failed else 0


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(prog="lint.py")
    ap.add_argument("--build", type=Path, default=Path("build/linux-x64"))
    ap.add_argument("--jobs", type=int, default=None)
    args = ap.parse_args(argv)
    return run_lint(args.build, args.jobs)


if __name__ == "__main__":
    raise SystemExit(main())
