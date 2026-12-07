#!/usr/bin/env python3
"""Port-side shims for decomp units that do not build as plain C, read from src/game/unit_fixes.toml.

Each entry names one unit and says, declaratively, how the port compiles it. The game's source is
never copied or edited:

    ["<image id>:<function the unit defines>"]
    defines = ["NAME=VALUE"]          # -D on the unit's command line
    includes = ["unit_fixes/x.h"]     # forced includes, in order
    declare = ["static s8 f(void)"]   # declared after the leading includes, before the first call
    declare_first = ["static s32 f(void)"]  # declared before the leading includes
    hide = ["NAME"]                   # the unit's own declaration of NAME wins over its headers'
    hide_in = ["dir/h.h NAME"]        # NAME is hidden in that one header, read first
    lvalue = ["NAME"]                 # the cast view macro NAME is made assignable

`declare` covers a call the 1997 compiler took as an implicit `int f()` before the unit's own
definition of `f` (a `static` one, or one returning another type): the definition's prototype
is declared up front. `declare_first` covers the same call made in a header's inline body: the
prototype comes before the unit's leading includes, after forced `includes` that give it its
types. `hide` covers a unit that declares a name with a different type,
qualifier or linkage than a header it includes (a `static` definition after a header prototype, a `volatile` or `const`
view): the unit's leading includes are read once with NAME renamed, so only the unit's own
declaration remains. `hide_in` covers two headers that disagree (a matching-only `volatile` view
against the shared plain one): the named header is read first with NAME renamed. `lvalue` covers `#define NAME ((T)X)` assigned through (cast-as-lvalue,
an old-compiler idiom): after the leading includes NAME becomes `(*(T*)&(X))`.

`tools/shim_units.py` derives the entries from the compiler's errors; the build applies an
entry only to a unit that fails without it.
"""

from __future__ import annotations

import re
import tomllib
from dataclasses import dataclass, field
from pathlib import Path

INCLUDE = re.compile(r'^\s*#\s*include\s+(["<])([^">]+)[">]')
CAST_VIEW = re.compile(
    r"^\s*#\s*define\s+(\w+)(\([^)]*\))?\s+\(\s*\(([^()]+?\**)\s*\)\s*(.+?)\s*\)\s*(?://.*|/\*.*)?$"
)


KINDS = ("defines", "includes", "hide_in", "declare_first", "declare", "hide", "lvalue")


@dataclass
class Fix:
    unit: Path
    defines: list[str] = field(default_factory=list)
    includes: list[str] = field(default_factory=list)
    hide_in: list[str] = field(default_factory=list)
    declare_first: list[str] = field(default_factory=list)
    declare: list[str] = field(default_factory=list)
    hide: list[str] = field(default_factory=list)
    lvalue: list[str] = field(default_factory=list)

    def kinds(self) -> list[str]:
        return [k for k in KINDS if getattr(self, k)]

    def args(self, toml_dir: Path, gen_dir: Path, search: list[Path]) -> list[str]:
        """Compiler arguments; writes the unit's generated shim header into gen_dir when needed."""
        args = [f"-D{d}" for d in self.defines]
        if self.hide and any((toml_dir / inc).exists() for inc in self.includes):
            # The rename also covers a hand shim, which may include the header that clashes.
            pre = gen_dir / (re.sub(r"[^\w]", "_", str(self.unit)) + ".hide.h")
            write_if_changed(pre, "".join(f"#define {n} bof3_port_hidden_{n}\n" for n in self.hide))
            args += ["-include", pre.as_posix()]
        for inc in self.includes:
            local = toml_dir / inc
            args += ["-include", local.resolve().as_posix() if local.exists() else inc]
        if self.hide_in or self.declare_first or self.declare or self.hide or self.lvalue:
            header = gen_dir / (re.sub(r"[^\w]", "_", str(self.unit)) + ".h")
            write_if_changed(header, shim_header(self, search))
            args += ["-include", header.as_posix()]
        return args


def write_if_changed(path: Path, text: str) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    if not path.exists() or path.read_text() != text:
        path.write_text(text)


def guarded(header: Path) -> bool:
    """Whether the header can be read twice: an include guard or `#pragma once` opens it."""
    lines = [line.strip() for line in header.read_text(errors="replace").splitlines()]
    code = [line for line in lines if line and not line.startswith(("/*", "*", "//"))]
    return bool(code) and (
        code[0].startswith("#pragma once")
        or (code[0].startswith("#ifndef") and len(code) > 1 and code[1].startswith("#define"))
    )


def resolve(name: str, quoted: bool, unit: Path, search: list[Path]) -> Path | None:
    for base in ([unit.parent] if quoted else []) + search:
        if (base / name).exists():
            return (base / name).resolve()
    return None


def leading_includes(unit: Path, search: list[Path]) -> list[str]:
    """The `#include` lines before the unit's first other line, up to the first header that cannot
    be read twice, each resolved like the unit would."""
    out = []
    in_comment = False
    for line in unit.read_text(errors="replace").splitlines():
        s = line.strip()
        if in_comment:
            in_comment = "*/" not in s
            continue
        if not s or s.startswith("//"):
            continue
        if s.startswith("/*"):
            in_comment = "*/" not in s
            continue
        m = INCLUDE.match(s)
        if not m:
            break
        found = resolve(m[2], m[1] == '"', unit, search)
        if found is None or not guarded(found):
            break
        out.append(f'"{found.as_posix()}"')
    return out


def cast_view(name: str, files: list[Path]) -> tuple[str, str, str] | None:
    """(parameters, type, expression) of `#define NAME ((T)X)` in the first of files that has it."""
    for f in files:
        for line in f.read_text(errors="replace").splitlines():
            m = CAST_VIEW.match(line)
            if m and m[1] == name:
                return m[2] or "", m[3].strip(), m[4]
    return None


def included_files(unit: Path, search: list[Path], limit: int = 200) -> list[Path]:
    """The unit and the headers it reaches through quoted includes, in first-seen order."""
    seen: list[Path] = []
    todo = [unit]
    while todo and len(seen) < limit:
        f = todo.pop(0)
        if f in seen or not f.exists():
            continue
        seen.append(f)
        for line in f.read_text(errors="replace").splitlines():
            m = INCLUDE.match(line)
            if m and m[1] == '"':
                for base in [f.parent, *search]:
                    if (base / m[2]).exists():
                        todo.append((base / m[2]).resolve())
                        break
    return seen


def shim_header(fix: Fix, search: list[Path]) -> str:
    lines = [
        f"/* Generated by tools/unit_fixes.py from src/game/unit_fixes.toml for {fix.unit}. */"
    ]
    for entry in fix.hide_in:
        header, name = entry.split()
        lines += [
            f"#define {name} bof3_port_hidden_{name}",
            f'#include "{header}"',
            f"#undef {name}",
        ]
    lines += [f"{d};" for d in fix.declare_first]
    lines += [f"#define {n} bof3_port_hidden_{n}" for n in fix.hide]
    lines += [f"#include {inc}" for inc in leading_includes(fix.unit, search)]
    lines += [f"#undef {n}" for n in fix.hide]
    lines += [f"{d};" for d in fix.declare]
    files = included_files(fix.unit, search)
    for n in fix.lvalue:
        view = cast_view(n, files)
        if view is None:
            lines.append(f"#error no cast view macro {n} found")
            continue
        params, typ, expr = view
        lines += [f"#undef {n}", f"#define {n}{params} (*({typ}*)&({expr}))"]
    return "\n".join(lines) + "\n"


def read(path: Path | None, by_key: dict[str, dict] | None = None) -> dict[str, Fix]:
    """Unit path (absolute) -> its fix. Entries are keyed `image:function` (tools/unit_keys.py);
    `by_key` maps keys to units, and without it the entries are returned under their keys."""
    if not path or not path.exists():
        return {}
    fixes = {}
    for key, row in tomllib.loads(path.read_text()).items():
        if by_key is None:
            fixes[key] = Fix(Path(key), **{k: row.get(k, []) for k in KINDS})
            continue
        if key not in by_key:
            raise SystemExit(f"unit_fixes: {path.name}: no unit defines {key}; the decomp moved on")
        f = by_key[key]["file"]
        fixes[f] = Fix(Path(f), **{k: row.get(k, []) for k in KINDS})
    return fixes
