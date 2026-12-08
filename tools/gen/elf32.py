from __future__ import annotations

import struct
from collections.abc import Callable
from dataclasses import dataclass
from pathlib import Path

SHT_SYMTAB = 2
SHT_NOBITS = 8
SHF_WRITE, SHF_ALLOC, SHF_EXECINSTR = 0x1, 0x2, 0x4
STT_OBJECT, STT_FUNC = 1, 2
SHN_ABS = 0xFFF1
STB_GLOBAL = 1


@dataclass
class Section:
    name: str
    type: int
    flags: int
    addr: int
    offset: int
    size: int

    @property
    def alloc(self) -> bool:
        return bool(self.flags & SHF_ALLOC)

    @property
    def exec(self) -> bool:
        return bool(self.flags & SHF_EXECINSTR)


@dataclass
class Symbol:
    name: str
    value: int
    size: int
    type: int
    bind: int
    shndx: int


def read_symbol_u32(
    symbols: list[Symbol],
    data: bytes,
    name: str,
    section_span: Callable[[int], tuple[int, int] | None],
) -> int | None:
    for s in symbols:
        if s.name != name:
            continue
        span = section_span(s.shndx)
        if span is None:
            continue
        base, size = span
        if s.value + 4 <= size and base + s.value + 4 <= len(data):
            return struct.unpack_from("<I", data, base + s.value)[0]
    return None


class Elf32:
    def __init__(self, path: Path):
        self.path = Path(path)
        self.data = self.path.read_bytes()
        d = self.data
        if d[:4] != b"\x7fELF" or d[4] != 1 or d[5] != 1:
            raise ValueError(f"{path}: not a little-endian ELF32 file")
        (shoff,) = struct.unpack_from("<I", d, 0x20)
        shentsize, shnum, shstrndx = struct.unpack_from("<HHH", d, 0x2E)
        raw = [struct.unpack_from("<IIIIIIIIII", d, shoff + i * shentsize) for i in range(shnum)]
        strtab = raw[shstrndx]
        names = d[strtab[4] : strtab[4] + strtab[5]]

        def cstr(blob: bytes, off: int) -> str:
            return blob[off : blob.index(b"\0", off)].decode()

        self.sections = [Section(cstr(names, r[0]), r[1], r[2], r[3], r[4], r[5]) for r in raw]
        self.symbols: list[Symbol] = []
        for r in raw:
            if r[1] != SHT_SYMTAB:
                continue
            link = raw[r[6]]
            sstr = d[link[4] : link[4] + link[5]]
            for i in range(r[5] // 16):
                name, value, size, info, _other, shndx = struct.unpack_from(
                    "<IIIBBH", d, r[4] + i * 16
                )
                if name:
                    self.symbols.append(
                        Symbol(cstr(sstr, name), value, size, info & 0xF, info >> 4, shndx)
                    )

    def section_bytes(self, sec: Section) -> bytes:
        if sec.type == SHT_NOBITS:
            return bytes(sec.size)
        return self.data[sec.offset : sec.offset + sec.size]

    def load_layout(self) -> tuple[int, int, int, int]:
        secs = [s for s in self.sections if s.alloc and s.size]
        first = min(secs, key=lambda s: s.addr)
        (word,) = struct.unpack_from("<I", self.section_bytes(first), 0)
        code = self.functions()
        if not code:
            return first.addr, word, 0, 0
        return first.addr, word, min(s.value for s in code), max(s.value + s.size for s in code)

    def functions(self) -> list[Symbol]:
        out = []
        for s in self.symbols:
            in_section = s.shndx not in (0, SHN_ABS) and s.shndx < len(self.sections)
            if s.type == STT_FUNC and in_section and self.sections[s.shndx].exec:
                out.append(s)
        return out

    def read_u32(self, name: str) -> int | None:
        def span(shndx: int) -> tuple[int, int] | None:
            if shndx in (0, SHN_ABS) or shndx >= len(self.sections):
                return None
            sec = self.sections[shndx]
            return (sec.offset, sec.size) if sec.type == 1 else None  # SHT_PROGBITS

        return read_symbol_u32(self.symbols, self.data, name, span)
