#!/usr/bin/env python3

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
from elf32 import STT_FUNC, Elf32  # noqa: E402
from images import Image, parse  # noqa: E402
from static_data import repoint as static_data_repoint  # noqa: E402

IDENT = re.compile(r"^[A-Za-z_][A-Za-z0-9_]*$")
ADDRESS_NAME = re.compile(r"^(?:[A-Z][A-Z0-9]*_)*(?:D|func|jtbl)_([0-9A-F]{8})$")
LD_LINE = re.compile(r"^(?:PROVIDE\()?([A-Za-z_]\w*) = (0x[0-9A-Fa-f]+)\)?;")
STT_SECTION, STT_FILE = 3, 4
STB_LOCAL = 0


def resident_names(path: Path, sym_prefix: str = "") -> dict[str, int]:
    out = {}
    for line in path.read_text().splitlines():
        if line.startswith("/* Names the other images"):
            break
        m = LD_LINE.match(line)
        if m:
            out[m[1].removeprefix(sym_prefix)] = int(m[2], 16)
    return out


def address_of(defined: dict, name: str) -> int | None:
    if name in defined:
        return defined[name][0]
    spelled = ADDRESS_NAME.match(name)
    return int(spelled[1], 16) if spelled else None


def image_symbols(image: Image) -> dict[str, tuple[int, int, bool]]:
    defined = {name: (addr, 0, False) for addr, name in image.data + image.imports}
    defined |= {name: (addr, size, True) for addr, size, name in image.funcs}
    return defined


def read_first_word(path: Path, image: Image, prefix: str, sym_prefix: str) -> int:
    at_load = [name for addr, name in image.data if addr == image.load]
    if not at_load:
        return 0
    is_elf = path.read_bytes()[:4] == b"\x7fELF"
    reader = Elf32(path) if is_elf else Coff32(path)
    for name in at_load:
        val = reader.read_u32(sym_prefix + prefix + name)
        if val:
            return val
    return 0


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


def classify(objects, own, defined, sdk, image_sdk, sym_prefix="", symbols_by_object=None):
    renamed: set[str] = set()
    native_funcs: set[str] = set()
    native_data: set[str] = set()
    local_names: set[str] = set()
    referenced: set[str] = set()
    for obj in objects:
        syms = (
            symbols_by_object[obj]
            if symbols_by_object is not None
            else object_symbols(obj, sym_prefix)
        )
        for s in syms:
            if not own(s.name):
                continue
            if s.shndx == 0:
                referenced.add(s.name)
                renamed.add(s.name)
            elif s.bind == STB_LOCAL:
                if s.type == STT_FUNC:
                    if address_of(defined, s.name) is None:
                        continue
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
    ap = argparse.ArgumentParser()
    ap.add_argument("--header", type=Path, required=True)
    ap.add_argument("--prefix", required=True)
    ap.add_argument(
        "--resident", type=Path, required=True, help="the resident images' address script"
    )
    ap.add_argument(
        "--sdk", type=Path, help="SDK names, never renamed: PsyZ and the shim define them"
    )
    ap.add_argument("--objcopy", default="objcopy")
    ap.add_argument("--ar", default="ar")
    ap.add_argument("--cc", default="gcc -m32", help="C compiler command used for relocatable link")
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
    objects = []
    for i, path in enumerate(inputs):
        if path.suffix != ".a":
            objects.append(path)
            continue
        if path.read_bytes()[:8] == b"!<thin>\n":
            names = subprocess.run(
                [ar, "t", str(path)], capture_output=True, text=True, check=True
            ).stdout.split()
            objects += [Path(n).resolve() for n in names]
            continue
        folder = into / str(i)
        folder.mkdir()
        subprocess.run([ar, "x", str(path.resolve())], cwd=folder, check=True)
        objects += sorted(folder.glob("*.o"))
    return objects


def run(args: argparse.Namespace) -> None:
    image = parse(args.header)
    defined = image_symbols(image)
    resident = resident_names(args.resident, args.sym_prefix)

    sdk = set(args.sdk.read_text().split()) if args.sdk else set()

    symbols_by_object = {
        obj: object_symbols(obj, args.sym_prefix) for obj in dict.fromkeys(args.objects)
    }

    image_sdk = {
        s.name
        for syms in symbols_by_object.values()
        for s in syms
        if s.shndx != 0 and s.bind != STB_LOCAL and s.name in sdk
    }

    defines = {
        s.name
        for syms in symbols_by_object.values()
        for s in syms
        if s.shndx != 0 and s.name not in sdk
    }

    def own(name: str) -> bool:
        if name in sdk:
            return name in image_sdk
        if name in defines:
            return True
        addr = address_of(defined, name)
        return addr is not None and resident.get(name) != addr

    renamed, native_funcs, native_data, local_names, referenced = classify(
        args.objects, own, defined, sdk, image_sdk, args.sym_prefix, symbols_by_object
    )

    p = args.sym_prefix
    args.out.parent.mkdir(parents=True, exist_ok=True)
    obj = args.out.with_suffix(".o")
    cc = [part for part in args.cc.split(";") if part and Path(part).stem.lower() != "ccache"]
    with tempfile.TemporaryDirectory(dir=args.out.parent) as tmp:
        tmpdir = Path(tmp)
        syms = tmpdir / "redefine.txt"
        syms.write_text("".join(f"{p}{n} {p}{args.prefix}{n}\n" for n in sorted(renamed)))
        glob = [f"--globalize-symbol={p}{args.prefix}{n}" for n in sorted(local_names)]
        static_data = local_names - native_funcs
        outs = []
        for i, item in enumerate(args.objects):
            out = tmpdir / f"{i:04d}_{item.name}"
            shutil.copyfile(item, out)
            static_data_repoint(out, static_data, p)
            subprocess.run([args.objcopy, f"--redefine-syms={syms}", *glob, str(out)], check=True)
            outs.append(str(out))
        if obj.exists():
            obj.unlink()
        if len(outs) == 1:
            shutil.move(outs[0], obj)
        elif outs:
            subprocess.run([*cc, "-r", "-nostdlib", "-o", str(obj) + ".tmp", *outs], check=True)
            shutil.move(str(obj) + ".tmp", obj)
        else:
            empty = tmpdir / "empty.c"
            empty.write_text("")
            subprocess.run([*cc, "-c", "-o", str(obj), str(empty)], check=True)

    lines = [f"/* Generated by tools/gen.py for {args.header.name}; never edit. */"]
    for name in sorted(renamed):
        if name in native_funcs:
            continue
        addr = address_of(defined, name)
        if addr is not None and (name in native_data or name in referenced):
            lines.append(f"{p}{args.prefix}{name} = 0x{addr:08X};")
    args.out.with_suffix(".ld").write_text("\n".join(lines) + "\n")

    entries = [
        [addr, size, args.prefix + name, name in native_funcs]
        for addr, size, name in sorted(image.funcs)
    ]
    begin, end = image.code
    first_word = read_first_word(obj, image, args.prefix, p)
    args.out.with_suffix(".json").write_text(
        json.dumps(
            {
                "image": image.id,
                "disc_id": image.disc_id,
                "functions": entries,
                "layout": [image.load, first_word, begin, end],
            }
        )
        + "\n"
    )


if __name__ == "__main__":
    main()
