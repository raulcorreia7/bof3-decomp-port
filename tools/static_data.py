"""Point an object's references to its `static` data at the data symbols themselves.

The assembler resolves a reference to a file-local datum against its section (`.data.NAME`
under -fdata-sections), so renaming the datum's symbol would not move it. Repointing each such
relocation at the datum's own symbol, at offset 0 of that section, keeps every addend and lets
`objcopy --globalize-symbol` and a linker-script assignment place the datum at its PS1 address,
where the game's loader puts the retail bytes. Little-endian i386 ELF and COFF objects.
"""

from __future__ import annotations

import struct
from pathlib import Path

SHT_SYMTAB, SHT_REL = 2, 9
STT_OBJECT, STT_SECTION = 1, 3
STB_LOCAL = 0
COFF_SYMBOL_SIZE = 18
COFF_RELOC_SIZE = 10
IMAGE_SYM_CLASS_STATIC = 3


def repoint(path: Path, names: set[str], sym_prefix: str = "") -> set[str]:
    """Rewrites `path` in place; returns the names of `names` whose references now use them."""
    data = bytearray(path.read_bytes())
    done = (
        _repoint_elf(data, names)
        if data[:4] == b"\x7fELF"
        else _repoint_coff(data, names, sym_prefix)
    )
    if done:
        path.write_bytes(bytes(data))
    return done


def _cstr(blob: bytes | bytearray, off: int) -> str:
    return bytes(blob[off : blob.index(b"\0", off)]).decode()


def _repoint_elf(d: bytearray, names: set[str]) -> set[str]:
    (shoff,) = struct.unpack_from("<I", d, 0x20)
    shentsize, shnum = struct.unpack_from("<HH", d, 0x2E)
    secs = [struct.unpack_from("<IIIIIIIIII", d, shoff + i * shentsize) for i in range(shnum)]
    symtab = next(s for s in secs if s[1] == SHT_SYMTAB)
    strtab = secs[symtab[6]]
    strings = d[strtab[4] : strtab[4] + strtab[5]]

    # section index -> its section symbol, and -> the one static datum at its offset 0
    section_sym: dict[int, int] = {}
    datum: dict[int, tuple[int, str]] = {}
    for i in range(symtab[5] // 16):
        name, value, _size, info, _other, shndx = struct.unpack_from(
            "<IIIBBH", d, symtab[4] + i * 16
        )
        if info & 0xF == STT_SECTION:
            section_sym[shndx] = i
        elif info >> 4 == STB_LOCAL and info & 0xF == STT_OBJECT and name and value == 0:
            sym = _cstr(strings, name)
            if sym in names:
                datum[shndx] = (i, sym)
    target = {section_sym[s]: datum[s] for s in datum if s in section_sym}

    done: set[str] = set()
    for sec in secs:
        if sec[1] != SHT_REL:
            continue
        for off in range(sec[4], sec[4] + sec[5], 8):
            (info,) = struct.unpack_from("<I", d, off + 4)
            hit = target.get(info >> 8)
            if hit:
                struct.pack_into("<I", d, off + 4, (hit[0] << 8) | (info & 0xFF))
                done.add(hit[1])
    return done


def _repoint_coff(d: bytearray, names: set[str], sym_prefix: str) -> set[str]:
    _machine, nsects, _ts, symtab_off, nsyms, opt_size, _flags = struct.unpack_from(
        "<HHIIIHH", d, 0
    )
    strtab_off = symtab_off + nsyms * COFF_SYMBOL_SIZE
    sec_base = 20 + opt_size
    sec_names = []
    for i in range(nsects):
        raw = bytes(d[sec_base + i * 40 : sec_base + i * 40 + 8])
        if raw[:1] == b"/":
            sec_names.append(_cstr(d, strtab_off + int(raw[1:].rstrip(b"\0"))))
        else:
            sec_names.append(raw.rstrip(b"\0").decode())

    section_sym: dict[int, int] = {}
    datum: dict[int, tuple[int, str]] = {}
    i = 0
    while i < nsyms:
        raw, value, sect, _type, sclass, naux = struct.unpack_from(
            "<8sIhHBB", d, symtab_off + i * COFF_SYMBOL_SIZE
        )
        if raw[:4] == b"\0\0\0\0":
            name = _cstr(d, strtab_off + struct.unpack_from("<I", raw, 4)[0])
        else:
            name = raw.rstrip(b"\0").decode()
        if sclass == IMAGE_SYM_CLASS_STATIC and 0 < sect <= nsects and value == 0:
            if naux and name == sec_names[sect - 1]:
                section_sym[sect] = i
            elif name.startswith(sym_prefix) and name[len(sym_prefix) :] in names:
                datum[sect] = (i, name[len(sym_prefix) :])
        i += 1 + naux
    target = {section_sym[s]: datum[s] for s in datum if s in section_sym}

    done: set[str] = set()
    for s in range(nsects):
        reloc_off, nrelocs = struct.unpack_from("<IxxxxH", d, sec_base + s * 40 + 24)
        for off in range(reloc_off, reloc_off + nrelocs * COFF_RELOC_SIZE, COFF_RELOC_SIZE):
            (sym,) = struct.unpack_from("<I", d, off + 4)
            hit = target.get(sym)
            if hit:
                struct.pack_into("<I", d, off + 4, hit[0])
                done.add(hit[1])
    return done
