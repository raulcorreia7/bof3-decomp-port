#!/usr/bin/env python3
"""Route files: include expansion, check statements, static VBlank positions, recording explain.

The game binary reads the input statements (at, wait, press, hold, tap, release, step). This module
handles the rest (include, require, shot, expect, compare, digest) and hands the binary a flattened
copy with one line per source line, so the binary's line numbers map back to the real file.
"""

from __future__ import annotations

import re
from dataclasses import dataclass
from pathlib import Path

TAP_VBLANKS = 8
RUNNER_WORDS = ("include", "require", "shot", "expect", "compare", "digest")
REQUIRES = {"fast-cd-load": "--fast-cd-load", "fast-story": "--fast-story"}
SHAPES = {
    "shot": r"[a-z0-9_]+",
    "expect": r"image \S+ loaded|no crash",
    "compare": r"(display|textures) to reference \w+ min [0-9.]+",
    "digest": r"audio",
}
ROUTES_DIR = Path(__file__).resolve().parent.parent / "tests/routes"


class RouteError(ValueError):
    pass


@dataclass(frozen=True)
class Line:
    file: Path
    number: int
    words: tuple[str, ...]
    step: str

    def where(self) -> str:
        return f"{self.file.name}:{self.number}"


@dataclass(frozen=True)
class Check:
    line: Line
    kind: str
    args: tuple[str, ...]
    at: str


@dataclass
class Route:
    lines: list[Line]
    flat: str
    requires: list[str]
    checks: list[Check]

    def source_line(self, flat_number: int) -> Line | None:
        return self.lines[flat_number - 1] if 0 < flat_number <= len(self.lines) else None


def split_words(raw: str) -> tuple[str, ...]:
    out: list[str] = []
    in_quotes = False
    escaped = False
    for ch in raw:
        if escaped:
            out.append(ch)
            escaped = False
            continue
        if ch == "\\" and in_quotes:
            out.append(ch)
            escaped = True
            continue
        if ch == '"':
            in_quotes = not in_quotes
        elif ch == "#" and not in_quotes:
            break
        out.append(ch)
    return tuple("".join(out).split())


def expand(path: Path, step: list[str], trail: tuple[Path, ...] = ()) -> list[Line]:
    if path in trail:
        raise RouteError(f"{path.name}: include cycle")
    out: list[Line] = []
    for number, raw in enumerate(path.read_text(encoding="utf-8").splitlines(), 1):
        words = split_words(raw)
        if words[:1] == ("step",):
            step[0] = " ".join(words[1:]).strip('"')
        line = Line(path, number, words, step[0])
        if words[:1] != ("include",):
            out.append(line)
            continue
        if len(words) != 2:
            raise RouteError(f'{line.where()}: expected "include ROUTE"')
        target = path.parent / f"{words[1]}.txt"
        if not target.is_file():
            raise RouteError(f"{line.where()}: no route {target.name}")
        out.extend(expand(target, step, (*trail, path)))
    return out


def position(anchor: str, offset: int | None) -> str | None:
    if offset is None:
        return None
    return f"{anchor}+{offset}" if anchor else str(offset)


def _advance_position(
    verb: str, args: tuple[str, ...], anchor: str, offset: int | None
) -> tuple[str, int | None]:
    if verb == "wait":
        args = args[1:] if args[:1] == ("until",) else args
        if args[:1] == ("vblanks",):
            return anchor, None if offset is None else offset + int(args[1])
        if args[:1] in (("image",), ("display",)):
            return f"{args[0]}:{args[1]}", 0
    elif verb in ("hold", "tap"):
        length = int(args[args.index("for") + 1]) if verb == "hold" else TAP_VBLANKS
        return anchor, None if offset is None else offset + length
    elif verb == "press" and "every" in args:
        tail = args[args.index("every") + 2 :]
        return anchor, int(tail[1]) + offset if tail[:1] == (
            "for",
        ) and offset is not None else None
    elif verb == "walk":
        if "for" in args:
            length = int(args[args.index("for") + 1])
            return anchor, None if offset is None else offset + length
        if "until" in args:
            tail = args[args.index("until") + 1 :]
            if tail[:1] in (("image",), ("display",)):
                return f"{tail[0]}:{tail[1]}", 0
            return anchor, None
    return anchor, offset


def load(path: Path) -> Route:
    lines = expand(path, [""])
    anchor, offset = "", 0
    requires: list[str] = []
    checks: list[Check] = []
    flat: list[str] = []
    for line in lines:
        words = line.words
        flat.append(" ".join(words) if words and words[0] not in RUNNER_WORDS else "")
        if words and words[0] == "at" and len(words) > 2 and words[1].isdigit():
            anchor, offset = "", int(words[1])
            words = words[2:]
        verb, args = (words[0], words[1:]) if words else ("", ())
        if verb in RUNNER_WORDS:
            if verb in SHAPES and not re.fullmatch(SHAPES[verb], " ".join(args)):
                raise RouteError(f"{line.where()}: expected {verb} {SHAPES[verb]}")
            if verb == "require":
                if not args or any(a not in REQUIRES for a in args):
                    raise RouteError(f"{line.where()}: require one of {sorted(REQUIRES)}")
                requires.extend(args)
            else:
                checks.append(Check(line, verb, args, position(anchor, offset) or ""))
        else:
            anchor, offset = _advance_position(verb, args, anchor, offset)
    return Route(lines, "\n".join(flat) + "\n", requires, checks)


Span = tuple[tuple[str, ...], str, int, int]

TAP_RUN_MIN = 3


def emit(spans: list[Span]) -> list[str]:
    """Readable statements for (buttons, anchor, from, length) spans in time order."""
    out: list[str] = []
    anchor, offset = "", 0
    i = 0
    while i < len(spans):
        buttons, span_anchor, start, length = spans[i]
        names = " ".join(buttons)
        if span_anchor != anchor:
            anchor, offset = span_anchor, 0
            if anchor:
                out.append("wait " + anchor.replace(":", " ", 1))
        run = 1
        while (
            anchor
            and length == TAP_VBLANKS
            and i + run < len(spans)
            and spans[i + run][:2] == (buttons, anchor)
            and spans[i + run][3] == TAP_VBLANKS
            and spans[i + run][2] - spans[i + run - 1][2] == spans[i + 1][2] - start
        ):
            run += 1
        gap = start - offset
        if anchor and gap > 0:
            out.append(f"wait vblanks {gap}")
        prefix = f"at {start} " if not anchor else ""
        if run >= TAP_RUN_MIN:
            period = spans[i + 1][2] - start
            total = (run - 1) * period + TAP_VBLANKS
            out.append(f"{prefix}press {names} every {period} for {total}")
            offset = start + total
            i += run
            continue
        verb = "tap" if anchor and length == TAP_VBLANKS else "hold"
        tail = "" if verb == "tap" else f" for {length}"
        out.append(f"{prefix}{verb} {names}{tail}")
        offset = start + length
        i += 1
    return out


def parse_recording(text: str) -> list[tuple[tuple[str, ...], int, int]]:
    spans = []
    for number, raw in enumerate(text.splitlines(), 1):
        words = split_words(raw)
        if not words:
            continue
        if len(words) < 6 or words[0] != "at" or words[2] != "hold" or words[-2] != "for":
            raise RouteError(f'line {number}: expected "at N hold BUTTONS for N"')
        spans.append((tuple(words[3:-2]), int(words[1]), int(words[-1])))
    return spans


def explain(text: str, installs: list[tuple[int, str]]) -> str:
    """Readable route for a recording; each press is anchored to the last image installed before it."""
    firsts: dict[str, int] = {}
    for vblank, name in installs:
        firsts.setdefault(name, vblank)
    ordered = sorted((v, n) for n, v in firsts.items())
    spans: list[Span] = []
    for buttons, start, length in parse_recording(text):
        seen = [(v, n) for v, n in ordered if v <= start]
        if seen:
            base, name = seen[-1]
            spans.append((buttons, f"image:{name}", start - base, length))
        else:
            spans.append((buttons, "", start, length))
    return "\n".join(emit(spans)) + "\n"


LEGACY_BUTTONS = (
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
)


def to_at_script(text: str) -> str:
    """Normalize a recording to 'at N hold ...' lines, converting legacy MASK@FROM-UNTIL."""
    words = [word for raw in text.splitlines() for word in split_words(raw)]
    if not words or "@" not in words[0]:
        return text
    spans: list[Span] = []
    for word in words:
        mask_text, rest = word.split("@", 1)
        match = re.fullmatch(r"((?:image|display):.+?\+)?(\d+)-(\d+)", rest)
        if match is None:
            raise RouteError(f"cannot read {word!r}")
        mask = int(mask_text, 16)
        names = tuple(n for bit, n in enumerate(LEGACY_BUTTONS) if mask >> bit & 1)
        start, until = int(match.group(2)), int(match.group(3))
        spans.append((names, (match.group(1) or "").rstrip("+"), start, until - start))
    lines = emit(spans)
    return ("\n".join(lines) + "\n") if lines else ""
