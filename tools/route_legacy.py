#!/usr/bin/env python3
"""One-off converter from the old MASK@[EVENT+]FROM-UNTIL route words to the readable language.

Usage: route_legacy.py OLD_FILE...   (prints the new statements; old crash-bundle input.txt files
hold absolute spans and convert to "at N hold ..." lines).
"""

from __future__ import annotations

import re
import sys
from pathlib import Path

import route

BUTTONS = [
    "select",
    "l3",
    "r3",
    "start",
    "up",
    "right",
    "down",
    "left",
    "l2",
    "r2",
    "l1",
    "r1",
    "triangle",
    "circle",
    "cross",
    "square",
]


def spans(text: str) -> list[route.Span]:
    out: list[route.Span] = []
    for raw in text.splitlines():
        for word in route.split_words(raw):
            mask_text, rest = word.split("@", 1)
            match = re.fullmatch(r"((?:image|display):.+?\+)?(\d+)-(\d+)", rest)
            if match is None:
                raise route.RouteError(f"cannot read {word!r}")
            mask = int(mask_text, 16)
            names = tuple(n for bit, n in enumerate(BUTTONS) if mask >> bit & 1)
            start, until = int(match.group(2)), int(match.group(3))
            out.append((names, (match.group(1) or "").rstrip("+"), start, until - start))
    return out


def is_legacy(text: str) -> bool:
    """Return True if any non-comment line uses MASK@FROM-UNTIL syntax."""
    for raw in text.splitlines():
        for word in route.split_words(raw):
            return "@" in word
    return False


def to_at_script(text: str) -> str:
    """Normalize a recording to 'at N hold ...' lines, converting legacy MASK@FROM-UNTIL."""
    if not is_legacy(text):
        return text
    lines = route.emit(spans(text))
    return ("\n".join(lines) + "\n") if lines else ""


def main(argv: list[str]) -> int:
    for name in argv:
        print(to_at_script(Path(name).read_text(encoding="utf-8")), end="")
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
