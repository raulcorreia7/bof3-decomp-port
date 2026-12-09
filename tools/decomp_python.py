#!/usr/bin/env python3
"""Run a decomp generator, reusing `native.py emit` output while its inputs are unchanged.

Usage: decomp_python.py --cache DIR SCRIPT [ARGS...]

The decomp runs `native.py emit` on every configure. Its output depends only on the decomp
checkout and the emitted image headers, so it is kept in DIR under a key of those inputs and
copied into the requested output folder. Every other command runs unchanged.
"""

from __future__ import annotations

import hashlib
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

KEEP = 4
STAMP = ".emit-key"
SOURCES = "sources.tsv"


def git(root: Path, *args: str) -> bytes:
    return subprocess.run(["git", "-C", str(root), *args], check=True, capture_output=True).stdout


def option(args: list[str], name: str) -> Path | None:
    return Path(args[args.index(name) + 1]).resolve() if name in args else None


def emit_key(root: Path, args: list[str], images: Path | None) -> str | None:
    digest = hashlib.sha256()
    try:
        digest.update(git(root, "rev-parse", "HEAD"))
        digest.update(git(root, "diff", "HEAD", "--binary"))
        untracked = git(root, "ls-files", "--others", "--exclude-standard", "-z")
    except (OSError, subprocess.CalledProcessError):
        return None
    for name in sorted(filter(None, untracked.split(b"\0"))):
        digest.update(name)
        digest.update((root / os.fsdecode(name)).read_bytes())
    for header in sorted(images.glob("*.image.h")) if images and images.is_dir() else ():
        digest.update(header.name.encode())
        digest.update(header.read_bytes())
    skip = {"--output-dir", "--images-dir"}
    kept = [a for i, a in enumerate(args) if a not in skip and (i == 0 or args[i - 1] not in skip)]
    digest.update("\0".join([str(root), sys.version, *kept[1:]]).encode())
    return digest.hexdigest()


def relocate(text: str, base: Path, target: Path) -> str:
    rows = [line.split("\t", 1) for line in text.splitlines()]
    return "".join(f"{target / Path(path).relative_to(base)}\t{rest}\n" for path, rest in rows)


def produce(cache: Path, key: str, args: list[str]) -> Path | None:
    entry = cache / key
    if entry.is_dir():
        return entry
    cache.mkdir(parents=True, exist_ok=True)
    staging = Path(tempfile.mkdtemp(prefix=f"{key}.", dir=cache))
    command = list(args)
    command[command.index("--output-dir") + 1] = str(staging)
    if subprocess.run([sys.executable, *command]).returncode != 0:
        shutil.rmtree(staging, ignore_errors=True)
        return None
    sources = staging / SOURCES
    sources.write_text(
        relocate(sources.read_text(encoding="utf-8"), staging, Path()), encoding="utf-8"
    )
    try:
        staging.rename(entry)
    except OSError:
        shutil.rmtree(staging, ignore_errors=True)
    entries = sorted(
        (p for p in cache.iterdir() if p.is_dir() and "." not in p.name), key=os.path.getmtime
    )
    for stale in entries[:-KEEP]:
        shutil.rmtree(stale, ignore_errors=True)
    return entry


def install(entry: Path, out: Path) -> None:
    for source in entry.rglob("*"):
        if source.is_dir():
            continue
        target = out / source.relative_to(entry)
        data = source.read_bytes()
        if source == entry / SOURCES:
            data = relocate(data.decode("utf-8"), Path(), out).encode("utf-8")
        if not target.is_file() or target.read_bytes() != data:
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_bytes(data)
    os.utime(entry)


def run(cache: Path, args: list[str]) -> int:
    out = option(args, "--output-dir")
    is_emit = len(args) > 1 and Path(args[0]).name == "native.py" and args[1] == "emit"
    key = (
        emit_key(Path(args[0]).resolve().parents[2], args, option(args, "--images-dir"))
        if is_emit
        else None
    )
    if out is None or key is None:
        return subprocess.run([sys.executable, *args]).returncode
    stamp = out / STAMP
    if stamp.is_file() and stamp.read_text(encoding="utf-8") == key and (out / SOURCES).is_file():
        return 0
    entry = produce(cache, key, args)
    if entry is None:
        return 1
    install(entry, out)
    stamp.write_text(key, encoding="utf-8")
    return 0


def main(argv: list[str]) -> int:
    if len(argv) < 3 or argv[0] != "--cache":
        print("usage: decomp_python.py --cache DIR SCRIPT [ARGS...]", file=sys.stderr)
        return 2
    return run(Path(argv[1]), argv[2:])


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
