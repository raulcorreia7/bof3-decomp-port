"""Strict Classic Speedrun: verify retail artifacts, never instrument the game."""

import argparse
import hashlib
import json
import subprocess
from pathlib import Path

DECOMP_COMMIT = "626a49ec7e83ae8e90ca8115c3b9ad3be14ce544"
SERIAL = "SLUS-00422"
ARTIFACTS = {
    "Breath of Fire III (USA).cue": (218, "046ea122a7720d758492ddc2545eb9e78d788461"),
    "Breath of Fire III (USA) (Track 1).bin": (
        442938048,
        "5745d9dde965ed0ec673ba071deb762355fa3e1a",
    ),
    "Breath of Fire III (USA) (Track 2).bin": (
        37396800,
        "d9f92af296360772e62caa4cb276de3fa74f5538",
    ),
}


def verify_artifacts(directory, expected=ARTIFACTS):
    """Check all bytes, not merely the executable or a stale receipt."""
    observed = {}
    for name, (size, sha1) in expected.items():
        path = directory / name
        if not path.is_file() or path.stat().st_size != size:
            raise ValueError(f"Missing or wrong-sized retail artifact: {name}")
        with path.open("rb") as stream:
            actual = hashlib.file_digest(stream, "sha1").hexdigest()
        if actual != sha1:
            raise ValueError(f"Non-matching retail artifact: {name}")
        observed[name] = actual
    return observed


def git_output(source, *args):
    return subprocess.check_output(["git", "-C", str(source), *args], text=True).strip()


def verify_checkout(source):
    if git_output(source, "rev-parse", "HEAD") != DECOMP_COMMIT:
        raise ValueError("Unapproved decomp commit; matching eligibility denied")
    if git_output(source, "status", "--porcelain", "--ignore-submodules=none"):
        raise ValueError("Dirty decomp checkout; matching eligibility denied")


def build_matching(source):
    verify_checkout(source)
    build = source / "build" / "speedrun-matching"
    subprocess.run(
        [
            "cmake",
            "-S",
            str(source),
            "-B",
            str(build),
            "-G",
            "Ninja",
            "-DREBOF3_BUILD_PSX=ON",
        ],
        check=True,
    )
    subprocess.run(["cmake", "--build", str(build), "--target", "check"], check=True)
    hashes = (build / "images.sha1").read_text().splitlines()
    if len(hashes) != 428:
        raise ValueError("Expected 428 verified retail code images")
    subprocess.run(["cmake", "--build", str(build), "--target", "disc"], check=True)
    verify_checkout(source)
    return source / "build" / "disc-rebuild" / "disc"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    source = parser.add_mutually_exclusive_group(required=True)
    source.add_argument("--decomp", type=Path, help="Build pinned original checkout")
    source.add_argument("--disc-dir", type=Path, help="Verify existing retail CUE/BIN")
    parser.add_argument("--timer", type=Path, help="Optional external manual timer executable")
    args = parser.parse_args()
    try:
        directory = (
            build_matching(args.decomp.resolve()) if args.decomp else args.disc_dir.resolve()
        )
        observed = verify_artifacts(directory)
        print(json.dumps({"serial": SERIAL, "retail_media": True, "sha1": observed}, indent=2))
        if args.timer:
            subprocess.Popen([str(args.timer.resolve(strict=True))])
    except (OSError, ValueError, subprocess.SubprocessError) as error:
        parser.exit(1, f"Classic Speedrun disabled: {error}\n")


if __name__ == "__main__":
    main()
