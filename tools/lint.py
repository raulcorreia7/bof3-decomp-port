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


def source_files(build: Path) -> list[str]:
    resolved = build.resolve()
    commands: list[dict[str, Any]] = json.loads((resolved / "compile_commands.json").read_text())
    roots = tuple((ROOT / folder).resolve() for folder in ("src", "tests"))
    return sorted(
        {
            str(source)
            for entry in commands
            if not entry["file"].endswith(".c")
            for source in [(Path(entry["directory"]) / entry["file"]).resolve()]
            if any(source.is_relative_to(root) for root in roots)
        }
    )


def select_sources(build: Path, changed: list[str] | None = None) -> tuple[list[str], bool]:
    sources = source_files(build)
    if not changed:
        return sources, False

    available = set(sources)
    selected = set()
    for path in changed:
        candidate = Path(path)
        if (
            not candidate.parts
            or candidate.is_absolute()
            or candidate.parts[0] not in ("src", "tests")
            or candidate.suffix not in (".cpp", ".cc", ".cxx")
        ):
            return sources, False
        source = (ROOT / candidate).resolve()
        if (
            (ROOT / candidate).is_symlink()
            or not (ROOT / candidate).is_file()
            or str(source) not in available
        ):
            return sources, False
        selected.add(str(source))
    return sorted(selected), True


def changed_paths() -> list[str] | None:
    try:
        if __package__:
            from .ci_changes import changed_paths as get_changed_paths
        else:
            from ci_changes import changed_paths as get_changed_paths

        commit = subprocess.check_output(
            ["git", "rev-list", "--parents", "-n", "1", "HEAD"], text=True
        ).split()
        if len(commit) != 3:
            print("lint: HEAD is not a two-parent PR merge; running full lint", file=sys.stderr)
            return None
        return get_changed_paths()
    except (ImportError, OSError, subprocess.SubprocessError) as error:
        print(f"lint: cannot classify changed paths ({error}); running full lint", file=sys.stderr)
        return None


def run_lint(build: Path, jobs: int | None = None, changed: list[str] | None = None) -> int:
    sources, filtered = select_sources(build, changed)
    if not sources:
        print(f"lint: no C++ sources in {build}/compile_commands.json", file=sys.stderr)
        return 1
    resolved = build.resolve()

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
    scope = "changed files" if filtered else "files"
    print(f"lint: {len(sources)} {scope}, {len(failed)} with findings")
    return 1 if failed else 0


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(prog="lint.py")
    ap.add_argument("--build", type=Path, default=Path("build/linux-x64"))
    ap.add_argument("--jobs", type=int, default=None)
    ap.add_argument(
        "--changed", action="store_true", help="lint changed standalone C++ translation units"
    )
    args = ap.parse_args(argv)
    changed = changed_paths() if args.changed else None
    return run_lint(args.build, args.jobs, changed)


if __name__ == "__main__":
    raise SystemExit(main())
