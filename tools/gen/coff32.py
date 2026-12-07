from __future__ import annotations

import struct
from pathlib import Path

from elf32 import SHN_ABS, STT_FUNC, STT_OBJECT, Symbol

IMAGE_FILE_MACHINE_I386 = 0x014C
IMAGE_SCN_CNT_CODE = 0x00000020
IMAGE_SCN_CNT_UNINITIALIZED_DATA = 0x00000080
IMAGE_SCN_MEM_EXECUTE = 0x20000000
IMAGE_SYM_CLASS_EXTERNAL = 2
IMAGE_SYM_CLASS_STATIC = 3
IMAGE_SYM_DTYPE_FUNCTION = 0x20
SHN_COMMON = 0xFFF2


class Coff32:
    def __init__(self, path: Path):
        self.path = Path(path)
        self.data = self.path.read_bytes()
        d = self.data
        machine, nsects, _ts, symtab_off, nsyms, opt_size, _flags = struct.unpack_from(
            "<HHIIIHH", d, 0
        )
        if machine != IMAGE_FILE_MACHINE_I386:
            raise ValueError(f"{path}: not an i386 COFF32 object")

        sec_base = 20 + opt_size
        sec_exec = [False]
        self.sec_raw: list[tuple[int, int, bool]] = [(0, 0, True)]
        for i in range(nsects):
            raw_size, raw_ptr = struct.unpack_from("<II", d, sec_base + i * 40 + 16)
            (chars,) = struct.unpack_from("<I", d, sec_base + i * 40 + 36)
            sec_exec.append(bool(chars & (IMAGE_SCN_CNT_CODE | IMAGE_SCN_MEM_EXECUTE)))
            self.sec_raw.append((raw_ptr, raw_size, bool(chars & IMAGE_SCN_CNT_UNINITIALIZED_DATA)))

        strtab_off = symtab_off + nsyms * 18
        self.symbols: list[Symbol] = []
        i = 0
        while i < nsyms:
            raw_name, value, sect, sym_type, sclass, naux = struct.unpack_from(
                "<8sIhHBB", d, symtab_off + i * 18
            )
            i += 1 + naux
            if sclass not in (IMAGE_SYM_CLASS_EXTERNAL, IMAGE_SYM_CLASS_STATIC):
                continue
            if raw_name[:4] == b"\0\0\0\0":
                (soff,) = struct.unpack_from("<I", raw_name, 4)
                end = d.index(b"\0", strtab_off + soff)
                name = d[strtab_off + soff : end].decode(errors="replace")
            else:
                name = raw_name.rstrip(b"\0").decode(errors="replace")
            if not name or name.startswith("."):
                continue

            bind = 1 if sclass == IMAGE_SYM_CLASS_EXTERNAL else 0
            if sect == -1:
                shndx = SHN_ABS
            elif sect == 0 and value > 0:
                shndx = SHN_COMMON
            else:
                shndx = max(sect, 0)
            in_exec = 0 < sect < len(sec_exec) and sec_exec[sect]
            is_func = (sym_type & 0xF0) == IMAGE_SYM_DTYPE_FUNCTION or in_exec
            stype = STT_FUNC if is_func else STT_OBJECT
            self.symbols.append(Symbol(name, value, 0, stype, bind, shndx))

    def read_u32(self, name: str) -> int | None:
        for s in self.symbols:
            if s.name != name or s.shndx <= 0 or s.shndx >= len(self.sec_raw):
                continue
            raw_ptr, raw_size, is_bss = self.sec_raw[s.shndx]
            if is_bss or s.value + 4 > raw_size:
                continue
            off = raw_ptr + s.value
            if off + 4 <= len(self.data):
                return struct.unpack_from("<I", self.data, off)[0]
        return None
