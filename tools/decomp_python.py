#!/usr/bin/env python3
"""Run a decomp generator, reusing `native.py emit` output while its inputs are unchanged.

Usage: decomp_python.py --cache DIR SCRIPT [ARGS...]

The decomp skips an unchanged `native.py emit` only within one output folder. Its output depends
only on the decomp checkout and the emitted image headers, and `sources.tsv` names files relative
to that folder, so it is kept in DIR under a key of those inputs and copied into the requested
output folder of every build. Every other command runs unchanged.
"""

from __future__ import annotations

import contextlib
import hashlib
import os
import shutil
import subprocess
import sys
import tempfile
from collections.abc import Iterator
from pathlib import Path

KEEP = 4
STAMP = ".emit-key"
SOURCES = "sources.tsv"
REQUIRED_OUTPUTS = (SOURCES, "slots.c", "native_slots.h")


@contextlib.contextmanager
def cache_lock(cache: Path) -> Iterator[None]:
    cache.mkdir(parents=True, exist_ok=True)
    lock_path = cache / ".emit.lock"
    with lock_path.open("a+b") as lock_file:
        if os.name == "nt":
            import msvcrt

            msvcrt.locking(lock_file.fileno(), msvcrt.LK_LOCK, 1)
            try:
                yield
            finally:
                lock_file.seek(0)
                msvcrt.locking(lock_file.fileno(), msvcrt.LK_UNLCK, 1)
        else:
            import fcntl

            fcntl.flock(lock_file.fileno(), fcntl.LOCK_EX)
            try:
                yield
            finally:
                fcntl.flock(lock_file.fileno(), fcntl.LOCK_UN)


def git(root: Path, *args: str) -> bytes:
    return subprocess.run(["git", "-C", str(root), *args], check=True, capture_output=True).stdout


def option(args: list[str], name: str) -> Path | None:
    return Path(args[args.index(name) + 1]).resolve() if name in args else None


def entry_valid(entry: Path) -> bool:
    return entry.is_dir() and all((entry / name).is_file() for name in REQUIRED_OUTPUTS)


def emit_key(root: Path, args: list[str], images: Path | None) -> str | None:
    digest = hashlib.sha256()
    try:
        digest.update(git(root, "rev-parse", "HEAD"))
        digest.update(git(root, "diff", "HEAD", "--binary", "--no-ext-diff"))
        untracked = git(root, "ls-files", "--others", "--exclude-standard", "-z")
    except (OSError, subprocess.CalledProcessError):
        return None
    for name in sorted(filter(None, untracked.split(b"\0"))):
        digest.update(name)
        candidate = root / os.fsdecode(name)
        if candidate.is_symlink() or not candidate.is_file():
            digest.update(b"<nonfile>")
            continue
        digest.update(candidate.read_bytes())
    for header in sorted(images.glob("*.image.h")) if images and images.is_dir() else ():
        digest.update(header.name.encode())
        digest.update(header.read_bytes())
    skip = {"--output-dir", "--images-dir"}
    kept = [a for i, a in enumerate(args) if a not in skip and (i == 0 or args[i - 1] not in skip)]
    digest.update("\0".join([str(root), sys.version, *kept[1:]]).encode())
    return digest.hexdigest()


def produce(cache: Path, key: str, args: list[str]) -> Path | None:
    entry = cache / key
    with cache_lock(cache):
        if entry_valid(entry):
            os.utime(entry)
            return entry
        if entry.exists():
            shutil.rmtree(entry, ignore_errors=True)
        staging = Path(tempfile.mkdtemp(prefix=f"{key}.", dir=cache))
        command = list(args)
        command[command.index("--output-dir") + 1] = str(staging)
        if subprocess.run([sys.executable, *command]).returncode != 0:
            shutil.rmtree(staging, ignore_errors=True)
            return None
        try:
            staging.rename(entry)
        except OSError:
            shutil.rmtree(staging, ignore_errors=True)
            if not entry_valid(entry):
                return None
        os.utime(entry)
        entries = sorted(
            (p for p in cache.iterdir() if p.is_dir() and "." not in p.name),
            key=os.path.getmtime,
        )
        for stale in entries[:-KEEP]:
            shutil.rmtree(stale, ignore_errors=True)
        return entry


def install(entry: Path, out: Path) -> None:
    out.mkdir(parents=True, exist_ok=True)
    expected: set[Path] = set()
    for source in entry.rglob("*"):
        if source.is_dir():
            continue
        rel = source.relative_to(entry)
        expected.add(rel)
        target = out / rel
        data = source.read_bytes()
        if not target.is_file() or target.read_bytes() != data:
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_bytes(data)
    for existing in list(out.rglob("*")):
        if existing.is_dir():
            continue
        rel = existing.relative_to(out)
        if rel != Path(STAMP) and rel not in expected:
            existing.unlink(missing_ok=True)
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
    if stamp.is_file() and stamp.read_text(encoding="utf-8") == key and entry_valid(out):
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
