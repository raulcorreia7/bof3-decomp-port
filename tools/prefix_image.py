#!/usr/bin/env python3
"""Give one overlay image's native objects their own namespace and PS1 addresses.

Overlays reuse names and addresses: hundreds of images load into the same windows, and the
same name can mean different addresses in different images. Each image's objects are
rewritten so that every name the image's ELF defines (or sees at an address of its own)
becomes `<prefix><name>`. Static functions and data are made global under that name: the
dispatch table reaches handler tables' targets, and static data gets its PS1 address like
global data (tools/static_data.py). Names the image shares with the resident executable
stay as they are.

Outputs:
- `<out>.a`: the renamed objects;
- `<out>.ld`: `<prefix><name> = 0x...;` for the image's data, global or static (overriding
  the native definition, so data lives in the bytes the game's loader copies into the window,
  and every load of the image starts from the disc's values) and for
  each function or datum the objects reference but the image has no native body for;
- `<out>.json`: dispatch entries `[address, size, hash, symbol]` for the image's native
  functions; the hash (FNV-1a over the retail function bytes) tells images apart when
  several share a window.

    tools/prefix_image.py --elf image.elf --prefix ov_etc_game_01__ --resident gen/resident.ld \
        --out gen/ov/etc_game_01 a.o b.o   (objects or archives of them)
"""

from __future__ import annotations

import argparse
import json
import re
import shutil
import subprocess
import sys
import tempfile
from dataclasses import replace
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from coff32 import Coff32  # noqa: E402
from elf32 import SHN_ABS, STT_FUNC, Elf32  # noqa: E402
from static_data import repoint as static_data_repoint  # noqa: E402

IDENT = re.compile(r"^[A-Za-z_][A-Za-z0-9_]*$")
COMPILER_LOCAL = re.compile(r"^(LM\d+|gcc2_compiled\.|__gnu_compiled_c|L\d+)$")
LD_LINE = re.compile(r"^(?:PROVIDE\()?([A-Za-z_]\w*) = (0x[0-9A-Fa-f]+)\)?;")
STT_SECTION, STT_FILE = 3, 4
STB_LOCAL = 0


def fnv1a(data: bytes) -> int:
    h = 0x811C9DC5
    for b in data:
        h = ((h ^ b) * 0x01000193) & 0xFFFFFFFF
    return h


def resident_names(path: Path, sym_prefix: str = "") -> dict[str, int]:
    out = {}
    for line in path.read_text().splitlines():
        m = LD_LINE.match(line)
        if m:
            name = m[1].removeprefix(sym_prefix) if sym_prefix else m[1]
            out[name] = int(m[2], 16)
    return out


def image_symbols(elf: Elf32) -> tuple[dict, dict]:
    """(names defined in the image's sections -> (address, size, is_func),
    absolute globals -> address)."""
    seen: dict[str, set] = {}
    defined: dict[str, tuple[int, int, bool]] = {}
    absolute: dict[str, int] = {}
    for s in elf.symbols:
        if (
            not IDENT.match(s.name)
            or COMPILER_LOCAL.match(s.name)
            or s.type in (STT_SECTION, STT_FILE)
        ):
            continue
        if s.shndx == SHN_ABS and not in_own_code(elf, s):
            if s.bind != STB_LOCAL:
                absolute[s.name] = s.value
            continue
        if s.shndx == SHN_ABS:  # a function of this image the decomp's script pins by address
            seen.setdefault(s.name, set()).add(s.value)
            defined[s.name] = (s.value, s.size, True)
            continue
        if s.shndx == 0 or s.shndx >= len(elf.sections) or not elf.sections[s.shndx].alloc:
            continue
        seen.setdefault(s.name, set()).add(s.value)
        is_func = s.type == STT_FUNC and elf.sections[s.shndx].exec
        defined[s.name] = (s.value, s.size, is_func)
    for name, values in seen.items():
        if len(values) > 1:
            del defined[name]  # ambiguous inside the image: leave it to the compiler
    return defined, absolute


def in_own_code(elf: Elf32, s) -> bool:
    """A sized function symbol whose address lies in one of the image's code sections."""
    return (
        s.type == STT_FUNC
        and s.size > 0
        and any(
            sec.alloc and sec.exec and sec.addr <= s.value < sec.addr + sec.size
            for sec in elf.sections
        )
    )


def function_hashes(elf: Elf32, defined: dict) -> dict[str, tuple[int, int]]:
    """name -> (size, hash) of each defined function's retail bytes."""
    starts = sorted({v[0] for v in defined.values() if v[2]})
    out = {}
    for name, (addr, size, is_func) in defined.items():
        if not is_func:
            continue
        for sec in elf.sections:
            if sec.alloc and sec.exec and sec.addr <= addr < sec.addr + sec.size:
                if size == 0:
                    later = [a for a in starts if a > addr]
                    size = (
                        min(later[0] if later else sec.addr + sec.size, sec.addr + sec.size) - addr
                    )
                blob = elf.section_bytes(sec)[addr - sec.addr : addr - sec.addr + size]
                out[name] = (size, fnv1a(blob))
                break
    return out


def object_symbols(path: Path, sym_prefix: str = "") -> list:
    is_elf = path.read_bytes()[:4] == b"\x7fELF"
    reader = Elf32(path) if is_elf else Coff32(path)
    out = []
    for s in reader.symbols:
        if s.type in (STT_SECTION, STT_FILE):
            continue
        if sym_prefix:
            if not s.name.startswith(sym_prefix):
                continue
            s = replace(s, name=s.name[len(sym_prefix) :])
        if IDENT.match(s.name):
            out.append(s)
    return out


def classify(objects, own, defined, absolute, sdk, image_sdk, sym_prefix=""):
    """(renamed, native functions, native data, static names, referenced) over the objects."""
    renamed: set[str] = set()
    native_funcs: set[str] = set()
    native_data: set[str] = set()
    local_names: set[str] = set()
    referenced: set[str] = set()
    for obj in objects:
        for s in object_symbols(obj, sym_prefix):
            # A name the objects define is the image's own whenever its ELF knows it.
            if not (
                own(s.name)
                or (
                    s.shndx != 0
                    and s.name in absolute
                    and (s.name not in sdk or s.name in image_sdk)
                )
            ):
                continue
            if s.shndx == 0:
                referenced.add(s.name)
                renamed.add(s.name)
            elif s.bind == STB_LOCAL:
                # Static data moves to its PS1 address like global data, once
                # static_data.repoint has its references name it.
                if s.type == STT_FUNC:
                    native_funcs.add(s.name)
                elif s.name in defined and not defined[s.name][2]:
                    native_data.add(s.name)
                else:
                    continue
                local_names.add(s.name)
                renamed.add(s.name)
            else:
                (native_funcs if s.type == STT_FUNC else native_data).add(s.name)
                renamed.add(s.name)

    return renamed, native_funcs, native_data, local_names, referenced


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--elf", type=Path, required=True)
    ap.add_argument("--prefix", required=True)
    ap.add_argument(
        "--resident", type=Path, required=True, help="the resident images' address script"
    )
    ap.add_argument(
        "--sdk", type=Path, help="SDK names, never renamed: PsyZ and the shim define them"
    )
    ap.add_argument("--objcopy", default="objcopy")
    ap.add_argument("--ar", default="ar")
    ap.add_argument(
        "--sym-prefix",
        default="",
        help="target C symbol prefix in native objects and linker scripts (e.g. '_' on 32-bit Windows)",
    )
    ap.add_argument("--out", type=Path, required=True, help="output path without extension")
    ap.add_argument("objects", nargs="*", type=Path)
    args = ap.parse_args()
    with tempfile.TemporaryDirectory() as unpacked:
        args.objects = unpack(args.objects, Path(unpacked), args.ar)
        run(args)


def unpack(inputs: list[Path], into: Path, ar: str) -> list[Path]:
    """The object files of the inputs: an archive is extracted, an object is taken as it is."""
    objects = []
    for i, path in enumerate(inputs):
        if path.suffix != ".a":
            objects.append(path)
            continue
        if path.read_bytes()[:8] == b"!<thin>\n":  # Meson's archives name their objects
            names = subprocess.run(
                [ar, "t", str(path)], capture_output=True, text=True, check=True
            ).stdout.split()
            objects += [Path(n).resolve() for n in names]  # relative to the build root
            continue
        folder = into / str(i)
        folder.mkdir()
        subprocess.run([ar, "x", str(path.resolve())], cwd=folder, check=True)
        objects += sorted(folder.glob("*.o"))
    return objects


def run(args: argparse.Namespace) -> None:
    elf = Elf32(args.elf)
    defined, absolute = image_symbols(elf)
    resident = resident_names(args.resident, args.sym_prefix)
    hashes = function_hashes(elf, defined)

    sdk = set(args.sdk.read_text().split()) if args.sdk else set()

    # An SDK function the image's own C defines (the logo carries libpress) is the image's
    # private copy; PsyZ serves every other SDK name.
    image_sdk = {
        s.name
        for obj in args.objects
        for s in object_symbols(obj, args.sym_prefix)
        if s.shndx != 0 and s.bind != STB_LOCAL and s.name in sdk
    }

    def own(name: str) -> bool:
        if name in sdk:
            return name in image_sdk
        if name in defined:
            return True
        return name in absolute and resident.get(name) != absolute[name]

    renamed, native_funcs, native_data, local_names, referenced = classify(
        args.objects, own, defined, absolute, sdk, image_sdk, args.sym_prefix
    )

    p = args.sym_prefix
    args.out.parent.mkdir(parents=True, exist_ok=True)
    lib = args.out.with_suffix(".a")
    with tempfile.TemporaryDirectory(dir=args.out.parent) as tmp:
        tmpdir = Path(tmp)
        syms = tmpdir / "redefine.txt"
        syms.write_text("".join(f"{p}{n} {p}{args.prefix}{n}\n" for n in sorted(renamed)))
        glob = [f"--globalize-symbol={p}{args.prefix}{n}" for n in sorted(local_names)]
        static_data = local_names - native_funcs
        outs = []
        for i, obj in enumerate(args.objects):
            out = tmpdir / f"{i:04d}_{obj.name}"
            shutil.copyfile(obj, out)
            static_data_repoint(out, static_data, p)
            subprocess.run([args.objcopy, f"--redefine-syms={syms}", *glob, str(out)], check=True)
            outs.append(str(out))
        if lib.exists():
            lib.unlink()
        if outs:
            subprocess.run([args.ar, "rcs", str(lib) + ".tmp", *outs], check=True)
            shutil.move(str(lib) + ".tmp", lib)
        else:
            subprocess.run([args.ar, "rcs", str(lib)], check=True)

    lines = [f"/* Generated by tools/prefix_image.py for {args.elf.name}; never edit. */"]
    for name in sorted(renamed):
        if name in native_funcs:
            continue
        addr = defined[name][0] if name in defined else absolute[name]
        if name in native_data or name in referenced:
            lines.append(f"{p}{args.prefix}{name} = 0x{addr:08X};")
    args.out.with_suffix(".ld").write_text("\n".join(lines) + "\n")

    # Every function of the image; one whose unit did not build has no native body, so a
    # call to it is reported by name and the count is known before the game runs.
    entries = []
    for name in sorted(hashes):
        size, h = hashes[name]
        entries.append([defined[name][0], size, h, args.prefix + name, name in native_funcs])
    image = args.elf.name.removesuffix(".elf").replace("+", "/")
    args.out.with_suffix(".json").write_text(
        json.dumps({"image": image, "functions": entries}) + "\n"
    )


if __name__ == "__main__":
    main()
