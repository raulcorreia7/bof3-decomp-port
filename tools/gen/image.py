#!/usr/bin/env python3

from __future__ import annotations

import argparse
import json
import re
import sys
import tomllib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import native_gen  # noqa: E402
from units import emit_images, load_manifest, load_units  # noqa: E402

ROOT = Path(__file__).resolve().parents[2]
SDK_UNITS = "src/engine/sdk/"
PORT_REPLACED_UNITS = frozenset(
    {
        "src/engine/cd/lz77/lz77_decode_begin.c",
        "src/engine/cd/lz77/lz77_decode_step.c",
    }
)
SDK_SOURCE = re.compile(r"\bLIB(API|C|C2|CARD|CD|ETC|GPU|GTE|GS|MATH|PRESS|SND|SPU)\b")


def sdk_names(decomp: Path) -> set[str]:
    names = set()
    proto = re.compile(r"\b([A-Za-z_]\w*)\s*\(")
    for psyq_dir in (ROOT / "src" / "psx" / "psyq", decomp / "include" / "psyq"):
        if psyq_dir.is_dir():
            for h in psyq_dir.rglob("*.h"):
                names |= set(proto.findall(h.read_text(errors="replace")))
    manifest = load_manifest(decomp)
    if manifest is not None and "sdk_names" in manifest:
        names |= set(manifest["sdk_names"])
        return names
    for line in (decomp / "config" / "sdk" / "library-units.jsonl").read_text().splitlines():
        row = json.loads(line)
        if row.get("symbol"):
            names.add(row["symbol"])
    for toml in (decomp / "config" / "symbols").glob("*.toml"):
        for table in tomllib.loads(toml.read_text()).values():
            for name, row in table.items():
                if isinstance(row, dict) and SDK_SOURCE.search(str(row.get("source", ""))):
                    names.add(name)
    return names


def cmd_units(args: argparse.Namespace) -> None:
    decomp = args.decomp.resolve()
    units = load_units(decomp)
    units = [
        u
        for u in units
        if not u["key"].startswith(SDK_UNITS)
        and u["image"] != "exe/logo"
        and u["key"] not in PORT_REPLACED_UNITS
    ]
    folder = args.gen / "images"
    emit_images(decomp, folder)
    sdk = sdk_names(decomp)

    res_set = set(args.image)
    ov_meta = (
        native_gen.write_overlay_prefix_headers(
            units, res_set, args.gen, sdk, decomp / "src", write_files=False
        )
        if args.overlays
        else {}
    )
    file_overrides: dict[str, str] = {}
    native_gen.write_resident_addr_wrappers(
        units, args.gen, file_overrides, decomp=decomp, ov_meta=ov_meta, img_dir=folder
    )
    if args.overlays:
        file_overrides.update(
            native_gen.write_static_fn_wrappers(
                units, res_set, args.gen, ov_meta, sdk, decomp / "src", decomp=decomp
            )
        )
    native_gen.write_if_changed(
        args.gen / "ov_meta.json", json.dumps(ov_meta, sort_keys=True) + "\n"
    )
    native_gen.write_sub_alias_wrappers(
        decomp,
        units,
        res_set,
        args.gen,
        sdk,
        file_overrides,
        args.sym_prefix,
        port_src=ROOT / "src",
        ov_meta=ov_meta,
    )

    groups: dict[tuple, list[str]] = {}
    for u in units:
        img = u["image"]
        if img not in res_set and not args.overlays:
            continue
        opts: list[str] = [f"-I{i}" for i in u["includes"]]
        if img in ov_meta:
            opts += ["-include", ov_meta[img]["header"]]
        groups.setdefault((img, tuple(opts)), []).append(file_overrides.get(u["file"], u["file"]))

    names: dict[str, int] = {}
    lines = []
    for (image, opts), files in sorted(groups.items()):
        base = "ov_" + image.replace("/", "_") if image not in res_set else "resident"
        n = names[base] = names.get(base, 0) + 1
        lines.append(f"{base}_{n}|{image}|{';'.join(opts)}|{';'.join(files)}")

    manifest_path = decomp / "exports" / "port_manifest.json"
    if manifest_path.is_file():
        deps = [manifest_path]
    else:
        deps = [
            decomp / "tools" / "emit_images.py",
            decomp / "config" / "sdk" / "library-units.jsonl",
        ]
        deps += sorted((decomp / "config" / "symbols").glob("*.toml"))
        deps += sorted((decomp / "config").glob("**/splat.yaml"))
    lines += [f"DEP|{d}" for d in deps]
    native_gen.write_if_changed(args.gen / "units.txt", "\n".join(lines) + "\n")
    native_gen.write_if_changed(args.gen / "probe.json", json.dumps({"decomp": decomp.as_posix()}))
    sys.stdout.write("\n".join(lines) + "\n")


def cmd_native(args: argparse.Namespace) -> None:
    decomp = args.decomp.resolve()
    units = load_units(decomp)
    units = [
        u
        for u in units
        if not u["key"].startswith(SDK_UNITS)
        and u["image"] != "exe/logo"
        and u["key"] not in PORT_REPLACED_UNITS
    ]
    emit_images(decomp, args.gen / "images")
    sdk = sdk_names(decomp)
    native_gen.generate_native_sources(decomp, args.gen, args.image, sdk, units, args.sym_prefix)


def main() -> None:
    ap = argparse.ArgumentParser()
    sub = ap.add_subparsers(dest="command", required=True)
    for name, fn in (("units", cmd_units), ("native", cmd_native)):
        p = sub.add_parser(name, help=name)
        p.set_defaults(fn=fn)
        p.add_argument("--decomp", type=Path, required=True)
        p.add_argument("--image", action="append", required=True)
        p.add_argument("--gen", type=Path, required=True)
        p.add_argument("--sym-prefix", default="")
    sub.choices["units"].add_argument("--overlays", action="store_true")
    args = ap.parse_args()
    args.fn(args)


if __name__ == "__main__":
    main()
