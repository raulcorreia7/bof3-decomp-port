#!/usr/bin/env python3
"""Derive src/game/unit_fixes.toml from the compiler's errors on the units the build drops.

Reads the probe command and the dropped list the last configure wrote (build/<dir>/gen), compiles
each dropped unit, turns each error it knows into a shim (see tools/unit_fixes.py), and repeats
until the unit builds or an error is left that no shim covers. Writes every entry that makes its
unit build, drops the entries of units that now build without one, and writes the units that still
fail, with their first error, to gen/unfixed.tsv.

    tools/shim_units.py --build build/meson [--check]
"""

from __future__ import annotations

import argparse
import json
import re
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from unit_fixes import INCLUDE, Fix, cast_view, included_files, read  # noqa: E402

ROOT = Path(__file__).resolve().parent.parent
TOML = ROOT / "src" / "game" / "unit_fixes.toml"
ERROR = re.compile(r"^(?P<file>[^:]+):(?P<line>\d+):\d+: (?P<kind>error|note): (?P<msg>.*)$")
NAMED = re.compile(
    r"(?:static declaration of|conflicting types for|conflicting type qualifiers for) ‘(\w+)’"
)
IDENT = re.compile(r"[A-Za-z_]\w*")
HEADER = """\
# Port-side shims: how the port compiles decomp units that do not build as plain C. Written by
# tools/shim_units.py from the compiler's errors (tools/unit_fixes.py has the kinds); the build
# applies an entry only when its unit fails without it, and warns when an entry is unused.
"""


def errors(cmd: list[str], unit: str) -> list[tuple[str, int, str, list[tuple[str, str]]]]:
    """(file, line, message, its notes as (file, message)) for each error."""
    cmd = [a for a in cmd if a != "-w"]  # the notes say whether an earlier declaration was implicit
    out = subprocess.run(cmd + ["-fsyntax-only", unit], capture_output=True, text=True).stderr
    found: list[list] = []
    for m in map(ERROR.match, out.splitlines()):
        if m and m["kind"] == "error":
            found.append([m["file"], int(m["line"]), m["msg"], []])
        elif m and found:
            found[-1][3].append((m["file"], m["msg"]))
    return [tuple(f) for f in found]


def definition(path: str, line: int, name: str) -> str | None:
    """The prototype of the function definition that starts at path:line."""
    text = " ".join(Path(path).read_text(errors="replace").splitlines()[line - 1 : line + 8])
    m = re.search(r"((?:static\s+)?[\w\s\*]*?\b" + name + r"\s*\([^)]*\))\s*[{;]", text)
    if not m:
        return None
    return re.sub(r"\b(MATCH|NON_MATCHING|INLINE)\s+", "", re.sub(r"\s+", " ", m[1])).strip()


def assigned_view(path: str, line: int, files: list[Path]) -> str | None:
    """The cast view macro on the left of the assignment at path:line."""
    text = Path(path).read_text(errors="replace").splitlines()[line - 1]
    lhs = re.split(r"(?<![=!<>])=(?!=)", text, maxsplit=1)[0]
    for name in IDENT.findall(lhs):
        if cast_view(name, files):
            return name
    return None


def header_includes(header: str, search: list[Path]) -> list[str]:
    """The quoted includes of `header` that resolve through the unit's include folders."""
    names = []
    for line in Path(header).read_text(errors="replace").splitlines():
        m = INCLUDE.match(line)
        if m and m[1] == '"' and any((base / m[2]).exists() for base in search):
            names.append(m[2])
    return names


def include_name(header: str, search: list[Path]) -> str | None:
    """How the unit's include folders name `header`."""
    path = Path(header).resolve()
    for base in search:
        if path.is_relative_to(base.resolve()):
            return str(path.relative_to(base.resolve()))
    return None


def learn(
    fix: Fix,
    file: str,
    line: int,
    msg: str,
    notes: list[tuple[str, str]],
    files: list[Path],
    search: list[Path],
) -> bool:
    """Adds the shim that answers one error; whether it added one."""
    if msg.startswith("lvalue required"):
        name = assigned_view(file, line, files)
        if name and name not in fix.lvalue:
            fix.lvalue.append(name)
            return True
        return False
    m = NAMED.search(msg)
    if not m:
        return False
    name = m[1]
    if name.startswith("bof3_port_"):
        return False
    previous = next(((f, n) for f, n in notes if n.startswith("previous")), ("", ""))
    if msg.startswith("static declaration") or "implicit declaration" in previous[1]:
        decl = definition(file, line, name)
        if not decl or decl in fix.declare or decl in fix.declare_first:
            return False
        if "implicit" in previous[1] and Path(previous[0]).suffix == ".h":
            # Called in a header's inline body: declared before that header, after its includes.
            fix.declare_first.append(decl)
            fix.includes += [
                i for i in header_includes(previous[0], search) if i not in fix.includes
            ]
            return True
        fix.declare.append(decl)
        if "implicit" not in previous[1] and previous[0] and Path(previous[0]).suffix == ".h":
            # A header's prototype ahead of the unit's static one: the static one is read first.
            fix.hide.append(name)
        return True
    if Path(file).suffix == ".h" and previous[0].endswith(".h") and previous[0] != file:
        # Two headers disagree: the earlier one's declaration is hidden.
        header = include_name(previous[0], search)
        entry = f"{header} {name}"
        if not header or entry in fix.hide_in:
            return False
        fix.hide_in.append(entry)
        return True
    if name in fix.hide:
        return False
    fix.hide.append(name)
    if "()’" in msg and previous[0]:
        # An old-style declaration against a header's prototype: that header is read first, so
        # its prototype stays and only the unit's own headers' declaration is hidden.
        header = Path(previous[0]).resolve()
        for base in search:
            if header.is_relative_to(base.resolve()):
                fix.includes.append(str(header.relative_to(base.resolve())))
                break
    return True


def derive(unit: dict, base: list[str], gen_dir: Path, fix: Fix | None) -> tuple[Fix | None, str]:
    path = Path(unit["file"])
    fix = fix or Fix(path)
    search = [Path(i) for i in unit["includes"]]
    cmd = base + [f"-I{i}" for i in unit["includes"]]
    files = included_files(path, search)
    for _ in range(6):
        found = errors(cmd + fix.args(TOML.parent, gen_dir, search), str(path))
        if not found:
            return fix, ""
        new = False
        for file, line, msg, note in found:
            new |= learn(fix, file, line, msg, note, files, search)
        if not new:
            file, line, msg, _ = found[0]
            return None, f"{Path(file).name}:{line}: {msg}"
    return None, "too many rounds"


def entry(rel: str, fix: Fix) -> str:
    lines = [f'["{rel}"]']
    for kind in fix.kinds():
        values = ", ".join(json.dumps(v) for v in getattr(fix, kind))
        lines.append(f"{kind} = [{values}]")
    return "\n".join(lines)


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--build", type=Path, required=True)
    ap.add_argument("--check", action="store_true", help="fail when the file would change")
    args = ap.parse_args()
    gen = args.build / "gen"
    probe = json.loads((gen / "probe.json").read_text())
    decomp = Path(probe["decomp"])
    units = {u["file"]: u for u in probe["units"]}
    existing = read(TOML, decomp)
    dropped = [str(decomp / line) for line in (gen / "dropped_units.txt").read_text().split()]
    base = probe["cc"] + probe["flags"]
    with ThreadPoolExecutor(6) as pool:
        results = list(
            pool.map(lambda f: derive(units[f], base, gen / "unit_fixes", existing.get(f)), dropped)
        )

    # An entry stays only while its unit needs it: units that build plain lose theirs.
    needed = set(probe.get("shimmed", []))
    fixes = {f: fx for f, fx in existing.items() if f in needed}
    unfixed = []
    for f, (fix, why) in zip(dropped, results, strict=False):
        if fix:
            fixes[f] = fix
        else:
            unfixed.append((str(Path(f).relative_to(decomp)), why))
    body = [entry(str(Path(f).relative_to(decomp)), fx) for f, fx in sorted(fixes.items())]
    text = HEADER + "\n" + "\n\n".join(body) + "\n"
    if args.check:
        if TOML.read_text() != text:
            sys.exit("shim_units: src/game/unit_fixes.toml is out of date; run make shims")
        print(f"shim_units: src/game/unit_fixes.toml is current ({len(fixes)} entries)")
        return
    TOML.write_text(text)
    (gen / "unfixed.tsv").write_text("".join(f"{u}\t{why}\n" for u, why in unfixed))
    counts: dict[str, int] = {}
    for fx in fixes.values():
        for kind in fx.kinds():
            counts[kind] = counts.get(kind, 0) + len(getattr(fx, kind))
    print(
        f"shim_units: {len(dropped) - len(unfixed)} of {len(dropped)} dropped units build with a shim; "
        f"{len(fixes)} entries ({', '.join(f'{k} {v}' for k, v in sorted(counts.items()))}); "
        f"{len(unfixed)} left in {gen / 'unfixed.tsv'}"
    )


if __name__ == "__main__":
    main()
