from __future__ import annotations

import re
from dataclasses import dataclass, field
from pathlib import Path

ROW = re.compile(r"^(IMAGE|FUNC|DATA|IMPORT)\((.*)\)$")


@dataclass
class Image:
    id: str = ""
    disc_id: str = ""
    load: int = 0
    end: int = 0
    module_id: int = 0
    funcs: list[tuple[int, int, str]] = field(default_factory=list)
    data: list[tuple[int, str]] = field(default_factory=list)
    imports: list[tuple[int, str]] = field(default_factory=list)

    @property
    def code(self) -> tuple[int, int]:
        if not self.funcs:
            return 0, 0
        return min(f[0] for f in self.funcs), max(f[0] + f[1] for f in self.funcs)


def path_of(folder: Path, image: str) -> Path:
    return folder / (image.replace("/", "+") + ".image.h")


def load(folder: Path, image: str) -> Image:
    return parse(path_of(folder, image))


def parse(path: Path) -> Image:
    out = Image()
    for line in path.read_text().splitlines():
        m = ROW.match(line)
        if not m:
            continue
        a = [x.strip().strip('"') for x in m[2].split(",")]
        if m[1] == "IMAGE":
            out.id, out.disc_id, out.load, out.end = a[0], a[1], int(a[2], 16), int(a[3], 16)
            out.module_id = int(a[4], 16) if len(a) >= 5 else 0
        elif m[1] == "FUNC":
            out.funcs.append((int(a[0], 16), int(a[1], 16), a[2]))
        else:
            (out.data if m[1] == "DATA" else out.imports).append((int(a[0], 16), a[1]))
    return out
