#!/usr/bin/env python3

from __future__ import annotations

import argparse
import json
import re
import shutil
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import image as gen_image  # noqa: E402
import native_gen  # noqa: E402
import units as gen_units  # noqa: E402

RESIDENT_IMAGES = frozenset({"exe/slus_004_22", "emi/etc/game/00"})


def read_defined_symbols(binary: Path, sym_prefix: str = "", nm_bin: str | None = None) -> set[str]:
    nm = nm_bin or shutil.which("nm")
    if not nm:
        raise RuntimeError("nm executable not found")
    proc = subprocess.run([nm, "-g", str(binary)], capture_output=True, text=True, check=False)
    if proc.returncode != 0:
        raise RuntimeError(f"{nm} -g {binary} failed: {proc.stderr.strip()}")
    defined: set[str] = set()
    for line in proc.stdout.splitlines():
        parts = line.split()
        if len(parts) < 2:
            continue
        if len(parts) == 2:
            sym_type, name = parts[0], parts[1]
        else:
            sym_type, name = parts[-2], parts[-1]
        if sym_type == "U":
            continue
        if sym_prefix and name.startswith(sym_prefix):
            name = name[len(sym_prefix) :]
        defined.add(name)
    return defined


def _read_resident_bss_globals(gen_dir: Path, sym_prefix: str = "") -> set[str]:
    rbss = gen_dir / "resident_bss.c"
    if not rbss.is_file():
        return set()
    syms: set[str] = set()
    for sym in re.findall(r"\.globl ([A-Za-z_][A-Za-z0-9_]*)", rbss.read_text()):
        if sym_prefix and sym.startswith(sym_prefix):
            sym = sym[len(sym_prefix) :]
        syms.add(sym)
    return syms


def _expected_overlay_symbol(
    fn: str,
    pref: str,
    static_slots: dict[str, str],
    unpref_funcs: set[str],
    ext_funcs: set[str],
) -> str | None:
    if fn in static_slots:
        return static_slots[fn]
    if fn in unpref_funcs:
        return fn
    if fn in ext_funcs:
        return pref + fn
    return None


def _check_overlay_image(
    m_img: dict,
    info: dict,
    defined_syms: set[str],
    sdk: set[str],
    allowed_bare: set[str],
    ov_bare_names: set[str],
) -> list[str]:
    img_id = m_img["id"]
    pref = info["prefix"]
    static_slots: dict[str, str] = info.get("static_fn_slots", {})
    unpref_funcs = set(info.get("unprefixed_funcs", []))
    unpref_vars = set(info.get("unprefixed_vars", []))
    ext_funcs = set(info.get("funcs", []))
    allowed_bare.update(unpref_funcs | unpref_vars)

    errors: list[str] = []
    for _, _, fn in m_img.get("funcs", []):
        if fn in sdk:
            continue
        ov_bare_names.add(fn)
        expected = _expected_overlay_symbol(fn, pref, static_slots, unpref_funcs, ext_funcs)
        if expected is not None and expected not in defined_syms:
            errors.append(f"missing linked symbol {expected} for {img_id}:{fn}")

    for _, var, _ in m_img.get("data", []):
        ov_bare_names.add(var)
    for var in info.get("vars", []):
        ov_bare_names.add(var)
        expected = pref + var
        if expected not in defined_syms:
            errors.append(f"missing linked variable {expected} for {img_id}:{var}")
    for var in unpref_vars:
        ov_bare_names.add(var)
        if var not in defined_syms:
            errors.append(f"missing unprefixed shared variable {var} for {img_id}")
    return errors


def _build_allowed_bare(
    manifest: dict,
    sub_alias_meta: dict,
    tramp_syms: dict[str, int],
    sdk: set[str],
    decomp: Path,
    gen_dir: Path,
    sym_prefix: str,
) -> set[str]:
    allowed_bare: set[str] = (
        set(sdk)
        | set(native_gen.PORT_RESIDENT_FUNCS)
        | {str(g["name"]) for g in manifest.get("grown_globals", [])}
        | {"g_AreaCellPrims", "bof3_fixup_overlay_entries"}
        | set(tramp_syms)
        | set(native_gen._scan_window_slot_syms(decomp, gen_dir))
        | _read_resident_bss_globals(gen_dir, sym_prefix)
    )
    for row in manifest.get("aliases", {}).values():
        if sym := row.get("symbol"):
            allowed_bare.add(str(sym))
    for sym in sub_alias_meta:
        if not sym.startswith("ov_"):
            allowed_bare.add(sym)
    return allowed_bare


def verify_linked_symbols(
    defined_syms: set[str],
    decomp: Path,
    gen_dir: Path,
    sym_prefix: str = "",
) -> list[str]:
    manifest = gen_units.load_manifest(decomp)
    if manifest is None:
        return ["missing exports/port_manifest.json"]
    ov_meta = json.loads((gen_dir / "ov_meta.json").read_text())
    sub_alias_meta = json.loads((gen_dir / "sub_alias_meta.json").read_text())
    tramp_syms: dict[str, int] = json.loads((gen_dir / "tramp_syms.json").read_text())

    errors: list[str] = []
    sdk = gen_image.sdk_names(decomp)
    allowed_bare = _build_allowed_bare(
        manifest, sub_alias_meta, tramp_syms, sdk, decomp, gen_dir, sym_prefix
    )

    ov_bare_names: set[str] = set()
    for m_img in manifest.get("images", []):
        img_id = m_img["id"]
        if img_id == "exe/logo" or not m_img.get("units"):
            continue
        if img_id in RESIDENT_IMAGES:
            allowed_bare.update(str(r[2]) for r in m_img.get("funcs", []))
            allowed_bare.update(str(r[1]) for r in m_img.get("data", []))
            allowed_bare.update(str(r[1]) for r in m_img.get("imports", []))
            continue
        info = ov_meta.get(img_id)
        if info is None:
            errors.append(f"missing ov_meta entry for overlay {img_id}")
            continue
        errors.extend(
            _check_overlay_image(m_img, info, defined_syms, sdk, allowed_bare, ov_bare_names)
        )

    for addr in sorted(set(tramp_syms.values())):
        slot_name = f"bof3_slot_{addr:08X}"
        if slot_name not in defined_syms:
            errors.append(f"missing import slot {slot_name}")

    leaked = sorted((defined_syms & ov_bare_names) - allowed_bare)
    for sym in leaked[:25]:
        errors.append(f"unprefixed overlay symbol leaked into linked binary: {sym}")
    if len(leaked) > 25:
        errors.append(f"... and {len(leaked) - 25} more leaked unprefixed overlay symbols")
    return errors


def main() -> None:
    ap = argparse.ArgumentParser(description="Verify linked overlay symbol prefixes and slots.")
    ap.add_argument("--decomp", type=Path, required=True)
    ap.add_argument("--gen", type=Path, required=True)
    ap.add_argument("--binary", type=Path, required=True)
    ap.add_argument("--sym-prefix", default="")
    ap.add_argument("--nm", default=None)
    args = ap.parse_args()

    defined = read_defined_symbols(args.binary, args.sym_prefix, args.nm)
    errors = verify_linked_symbols(
        defined, args.decomp.resolve(), args.gen.resolve(), args.sym_prefix
    )
    if errors:
        for err in errors:
            sys.stderr.write(f"symbol-check: {err}\n")
        sys.exit(1)
    sys.stdout.write(
        f"symbol-check: verified {len(defined)} defined symbols in {args.binary.name}\n"
    )


if __name__ == "__main__":
    main()
