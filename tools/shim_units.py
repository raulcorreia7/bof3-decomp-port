#!/usr/bin/env python3
"""Derive src/game/unit_fixes.toml from the compiler's errors on the units that fail to build.

Builds with `ninja -k 0`, takes the compile command of each unit that fails from the compile
database, turns each error it knows into a shim (see tools/unit_fixes.py), and repeats
until the unit builds or an error is left that no shim covers. Writes every entry that makes its
unit build and prints the units that still fail, with their first error.

    tools/shim_units.py --build build/meson [--check]
"""

from __future__ import annotations

import argparse
import json
import re
import shlex
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from unit_fixes import INCLUDE, KINDS, Fix, cast_view, included_files, read  # noqa: E402
from unit_keys import unit_key  # noqa: E402
from units import load_units  # noqa: E402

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


def errors(
    cmd: list[str], unit: str, cwd: str | None = None
) -> list[tuple[str, int, str, list[tuple[str, str]]]]:
    """(file, line, message, its notes as (file, message)) for each error."""
    cmd = [a for a in cmd if a != "-w"]  # the notes say whether an earlier declaration was implicit
    run = cmd + ["-fdiagnostics-color=never", "-fsyntax-only", unit]
    out = subprocess.run(run, capture_output=True, text=True, cwd=cwd).stderr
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


def derive(
    unit: dict, base: list[str], gen_dir: Path, fix: Fix | None, cwd: str | None = None
) -> tuple[Fix | None, str]:
    path = Path(unit["file"])
    fix = fix or Fix(path)
    search = [Path(i) for i in unit["includes"]]
    cmd = base + [f"-I{i}" for i in unit["includes"]]
    files = included_files(path, search)
    for _ in range(6):
        found = errors(cmd + fix.args(TOML.parent, gen_dir, search), str(path), cwd)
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


def failed_units(build: Path) -> list[dict]:
    """The compile-database entries of the units ninja failed to build."""
    out = subprocess.run(["ninja", "-C", str(build), "-k", "0"], capture_output=True, text=True)
    failed = {m[1] for m in re.finditer(r"^FAILED: (?:\[[^\]]*\] )?(\S+)", out.stdout, re.M)}
    commands = json.loads((build / "compile_commands.json").read_text())
    return [c for c in commands if c.get("output") in failed]


def base_command(entry: dict) -> list[str]:
    """The entry's compile command without its output, dependency and source arguments."""
    cmd = shlex.split(entry["command"])
    skip = {"-o", "-MQ", "-MF"}
    keep = []
    it = iter(cmd)
    for a in it:
        if a in skip:
            next(it, None)
        elif a not in ("-c", "-MD") and not a.endswith(entry["file"]):
            keep.append(a)
    return keep


def without(cmd: list[str], extra: list[str]) -> list[str]:
    """`cmd` minus the arguments `extra` added: each `-include X` pair and each `-D`."""
    pairs = {extra[i + 1] for i, a in enumerate(extra) if a == "-include"}
    out = []
    it = iter(cmd)
    for a in it:
        if a == "-include":
            path = next(it)
            if path not in pairs:
                out += [a, path]
        elif a not in extra:
            out.append(a)
    return out


def unused(build: Path, decomp: Path) -> list[str]:
    """The toml entries whose unit compiles without them."""
    by_file = {u["file"]: u for u in load_units(decomp)}
    commands = {
        (Path(c["directory"]) / c["file"]).resolve().as_posix(): c
        for c in json.loads((build / "compile_commands.json").read_text())
    }
    rows = read(TOML)
    gone = []
    for file, unit in by_file.items():
        key = unit_key(unit)
        if key not in rows or file not in commands:
            continue
        fix = Fix(Path(file), **{k: getattr(rows[key], k) for k in KINDS})
        cmd = base_command(commands[file])
        search = [Path(a[2:]) for a in cmd if a.startswith("-I")]
        extra = fix.args(TOML.parent, build / "src/game" / "unit_fixes", search)
        if not errors(without(cmd, extra), file, commands[file]["directory"]):
            gone.append(key)
    return gone


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--build", type=Path, required=True)
    ap.add_argument("--check", action="store_true", help="fail when a unit does not build")
    ap.add_argument("--unused", action="store_true", help="list the entries no unit needs")
    ap.add_argument("--drop", type=Path, help="remove the entries named in this file")
    args = ap.parse_args()
    build = args.build.resolve()
    if args.drop:
        gone = set(args.drop.read_text().split())
        fixes = {k: v for k, v in read(TOML).items() if k not in gone}
        body = [entry(k, fx) for k, fx in sorted(fixes.items())]
        TOML.write_text(HEADER + "\n" + "\n\n".join(body) + "\n")
        print(f"shim_units: dropped {len(gone)} entries, {len(fixes)} left")
        return
    if args.unused:
        decomp = Path(json.loads((build / "src/game/probe.json").read_text())["decomp"])
        gone = unused(build, decomp)
        print("\n".join(gone) if gone else "shim_units: every entry is needed")
        return
    failing = failed_units(build)
    if args.check:
        if failing:
            sys.exit(f"shim_units: {len(failing)} units do not build; run make shims")
        print("shim_units: every unit builds")
        return
    decomp = Path(json.loads((build / "src/game/probe.json").read_text())["decomp"])
    by_file = {u["file"]: u for u in load_units(decomp)}
    if not failing:
        (build / "src/game/unfixed.tsv").write_text("")
        print("shim_units: every unit builds")
        return
    fixes = read(TOML)
    unfixed = []
    for entry_ in failing:
        file = (Path(entry_["directory"]) / entry_["file"]).resolve().as_posix()
        key = unit_key(by_file[file])
        cmd = base_command(entry_)
        includes = [a[2:] for a in cmd if a.startswith("-I")]
        fix, why = derive(
            {"file": file, "includes": includes},
            cmd,
            build / "src/game" / "unit_fixes",
            fixes.get(key),
            entry_["directory"],
        )
        if fix:
            fixes[key] = fix
        else:
            unfixed.append((key, why))
    body = [entry(k, fx) for k, fx in sorted(fixes.items())]
    TOML.write_text(HEADER + "\n" + "\n\n".join(body) + "\n")
    (build / "src/game/unfixed.tsv").write_text("".join(f"{k}\t{w}\n" for k, w in unfixed))
    for key, why in unfixed:
        print(f"shim_units: {key}: {why}")
    print(
        f"shim_units: {len(failing)} failing units, {len(failing) - len(unfixed)} shimmed, {len(unfixed)} left"
    )


if __name__ == "__main__":
    main()
