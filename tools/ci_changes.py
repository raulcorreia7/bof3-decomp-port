"""Read both sides of PR renames without quoting or trimming filenames."""

import os
import re
import subprocess

PROSE_PATHS = {
    "CONTRIBUTING.md",
    "CHANGELOG.md",
    "docs/architecture.md",
    "docs/building.md",
    "docs/observe.md",
    "docs/pgxp-spike.md",
    "docs/porting.md",
    "docs/qol.md",
    "docs/releasing.md",
    "docs/retroachievements.md",
    "docs/routes.md",
    "docs/settings.md",
    "docs/testing.md",
    "docs/tiers.md",
    "docs/virtual-disc.md",
}


def changed_paths() -> list[str]:
    paths = subprocess.check_output(
        [
            "git",
            "diff",
            "--no-renames",
            "--ignore-submodules=none",
            "--name-only",
            "-z",
            "HEAD^1",
            "HEAD",
            "--",
        ]
    )
    return [os.fsdecode(path) for path in paths.split(b"\0") if path]


def docs_only(base: str, head: str, *, pull_request: bool = False) -> bool:
    if not re.fullmatch(r"[0-9a-f]{40}", base) or not re.fullmatch(r"[0-9a-f]{40}", head):
        return False
    try:
        checked_out = subprocess.check_output(
            ["git", "rev-parse", "--verify", "-q", "HEAD"], text=True
        ).strip()
        if pull_request:
            parents = [
                subprocess.check_output(
                    ["git", "rev-parse", "--verify", "-q", f"HEAD^{n}"], text=True
                ).strip()
                for n in (1, 2)
            ]
            if parents != [base, head]:
                return False
            target = "HEAD"
        else:
            if checked_out != head:
                return False
            ancestor = subprocess.run(
                ["git", "merge-base", "--is-ancestor", base, head], check=False
            )
            if ancestor.returncode:
                return False
            target = head
        changes = subprocess.check_output(
            [
                "git",
                "diff",
                "--name-status",
                "--no-renames",
                "--ignore-submodules=none",
                "-z",
                base,
                target,
                "--",
            ]
        )
    except (OSError, subprocess.SubprocessError):
        return False

    records = changes.split(b"\0")
    if len(records) < 3 or len(records) % 2 == 0 or records[-1]:
        return False
    return all(
        status == b"M" and os.fsdecode(path) in PROSE_PATHS
        for status, path in zip(records[:-1:2], records[1::2], strict=True)
    )
