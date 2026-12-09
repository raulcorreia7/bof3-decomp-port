#!/usr/bin/env python3
"""Per-VBlank digest parity and first-diverging-VBlank bisection harness.

Runs `bof3 --vanilla --headless --frames N --digest-log ...` and, in reference mode, the PS1
interpreter (`tools/reference` `digest` and `bof3-reference`, backed by `bof3-player`'s
`psx-machine`). Every count is a VBlank. Self mode compares all five domains (`ram`,
`scratchpad`, `vram`, `spu_ram`, `audio_pcm`) of two port runs exactly. Reference mode aligns
both runs on a display event (`display:K`: the K-th time the display turns on after being off
for two VBlanks), compares SPU RAM and audio digests from there, and compares VRAM at
checkpoints with the tolerant pixel share `tools/gen.py compare` uses; RAM layouts differ by
design and are not compared.
"""

from __future__ import annotations

import argparse
import os
import re
import shutil
import subprocess
import sys
import tempfile
from collections.abc import Sequence
from dataclasses import dataclass
from pathlib import Path

DOMAINS: tuple[str, ...] = ("ram", "scratchpad", "vram", "spu_ram", "audio_pcm")
REFERENCE_DOMAINS: tuple[str, ...] = ("spu_ram", "audio_pcm")
DISPLAY_OFF_DEBOUNCE = 2
DEFAULT_SYNC = "display:2"
DEFAULT_CHECKPOINTS = "display:2+0,display:2+400,display:2+1436"
VRAM_RECTS: tuple[tuple[str, str], ...] = (
    ("320,0,704,512", "1.0"),
    ("0,0,320,240", "0.98"),
    ("0,240,320,240", "0.98"),
)
SKIP_EXIT_CODE = 77

SCENARIOS: dict[str, int] = {
    "boot": 120,
    "logo": 600,
    "title": 1920,
    "attract": 2400,
}

REPO_ROOT = Path(__file__).resolve().parents[2]


@dataclass(frozen=True)
class DigestRow:
    vblank: int
    ram: str
    scratchpad: str
    vram: str
    spu_ram: str
    audio_pcm: str
    display: bool = False

    def value(self, domain: str) -> str:
        return getattr(self, domain)


@dataclass(frozen=True)
class Divergence:
    index: int
    expected_vblank: int
    actual_vblank: int
    domains: tuple[str, ...]
    expected: DigestRow
    actual: DigestRow


@dataclass(frozen=True)
class ComparisonResult:
    scenario: str
    compared_vblanks: int
    expected_count: int
    actual_count: int
    vblank_offset: int
    first_divergence: Divergence | None
    per_domain_first: dict[str, int | None]

    @property
    def passed(self) -> bool:
        return self.compared_vblanks > 0 and self.first_divergence is None


def parse_digest_log(path: Path) -> list[DigestRow]:
    rows: list[DigestRow] = []
    with path.open(encoding="utf-8") as handle:
        for line_no, raw in enumerate(handle, start=1):
            text = raw.strip()
            if not text or text.startswith("#"):
                continue
            parts = text.split("\t")
            if line_no == 1 and parts[0] in ("frame", "vblank"):
                continue
            if len(parts) not in (6, 7):
                raise ValueError(
                    f"{path}:{line_no}: expected 6 or 7 tab-separated columns, got {len(parts)}"
                )
            rows.append(
                DigestRow(
                    vblank=int(parts[0]),
                    ram=parts[1].lower(),
                    scratchpad=parts[2].lower(),
                    vram=parts[3].lower(),
                    spu_ram=parts[4].lower(),
                    audio_pcm=parts[5].lower(),
                    display=len(parts) == 7 and parts[6] == "1",
                )
            )
    return rows


def display_edges(rows: Sequence[DigestRow]) -> list[int]:
    """VBlanks where the display turns on after being off for DISPLAY_OFF_DEBOUNCE rows."""
    edges: list[int] = []
    off_run = 0
    for row in rows:
        if row.display and off_run >= DISPLAY_OFF_DEBOUNCE:
            edges.append(row.vblank)
        off_run = 0 if row.display else off_run + 1
    return edges


def event_vblank(rows: Sequence[DigestRow], event: str) -> int | None:
    match = re.fullmatch(r"display:(\d+)", event)
    if match is None:
        raise ValueError(f"unknown sync event {event!r}; use display:K")
    edges = display_edges(rows)
    nth = int(match.group(1))
    return edges[nth - 1] if 0 < nth <= len(edges) else None


def _rows_equal(expected: DigestRow, actual: DigestRow, domains: Sequence[str]) -> bool:
    return all(expected.value(d) == actual.value(d) for d in domains)


def _differing_domains(
    expected: DigestRow, actual: DigestRow, domains: Sequence[str]
) -> tuple[str, ...]:
    return tuple(d for d in domains if expected.value(d) != actual.value(d))


def align_rows(
    expected: Sequence[DigestRow], actual: Sequence[DigestRow], vblank_offset: int = 0
) -> tuple[Sequence[DigestRow], Sequence[DigestRow]]:
    """Align two digest series with an optional VBlank offset (positive skips leading actual rows)."""
    if vblank_offset > 0:
        actual = actual[vblank_offset:]
    elif vblank_offset < 0:
        expected = expected[-vblank_offset:]
    count = min(len(expected), len(actual))
    return expected[:count], actual[:count]


def bisect_first_divergence(
    expected: Sequence[DigestRow],
    actual: Sequence[DigestRow],
    domains: Sequence[str] = DOMAINS,
) -> int | None:
    """Locate the earliest index where any checked domain differs.

    Uses prefix-equality checking (exact O(N) scan with binary-search verification over
    monotonic prefix-match predicate) so non-monotonic re-convergence later in a run
    never hides an earlier divergence.
    """
    count = min(len(expected), len(actual))
    if count == 0:
        return None
    mismatch_prefix: list[bool] = []
    seen_mismatch = False
    for idx in range(count):
        if not seen_mismatch and not _rows_equal(expected[idx], actual[idx], domains):
            seen_mismatch = True
        mismatch_prefix.append(seen_mismatch)
    if not seen_mismatch:
        return None
    lo, hi = 0, count - 1
    while lo < hi:
        mid = (lo + hi) // 2
        if mismatch_prefix[mid]:
            hi = mid
        else:
            lo = mid + 1
    return lo


def compare_digests(
    scenario: str,
    expected: Sequence[DigestRow],
    actual: Sequence[DigestRow],
    domains: Sequence[str] = DOMAINS,
    vblank_offset: int = 0,
) -> ComparisonResult:
    aligned_exp, aligned_act = align_rows(expected, actual, vblank_offset=vblank_offset)
    compared = len(aligned_exp)
    first_idx = bisect_first_divergence(aligned_exp, aligned_act, domains=domains)
    first_div: Divergence | None = None
    if first_idx is not None:
        exp_row = aligned_exp[first_idx]
        act_row = aligned_act[first_idx]
        first_div = Divergence(
            index=first_idx,
            expected_vblank=exp_row.vblank,
            actual_vblank=act_row.vblank,
            domains=_differing_domains(exp_row, act_row, domains),
            expected=exp_row,
            actual=act_row,
        )

    per_domain: dict[str, int | None] = {}
    for domain in domains:
        idx = bisect_first_divergence(aligned_exp, aligned_act, domains=(domain,))
        per_domain[domain] = aligned_act[idx].vblank if idx is not None else None

    return ComparisonResult(
        scenario=scenario,
        compared_vblanks=compared,
        expected_count=len(expected),
        actual_count=len(actual),
        vblank_offset=vblank_offset,
        first_divergence=first_div,
        per_domain_first=per_domain,
    )


def format_summary_table(results: Sequence[ComparisonResult]) -> str:
    header = (
        f"{'Scenario':<14} {'VBlanks':>7} {'Offset':>6} {'Status':<6} "
        f"{'First Div VBlank':>16}  {'Diverged Domains'}"
    )
    sep = "-" * len(header)
    lines = [header, sep]
    for res in results:
        status = "PASS" if res.passed else "FAIL"
        if res.first_divergence is None:
            div_frame = "-"
            div_domains = "-" if res.compared_vblanks > 0 else "no VBlanks"
        else:
            div_frame = str(res.first_divergence.actual_vblank)
            div_domains = ",".join(res.first_divergence.domains)
        lines.append(
            f"{res.scenario:<14} {res.compared_vblanks:>7d} {res.vblank_offset:>+6d} "
            f"{status:<6} {div_frame:>16}  {div_domains}"
        )
    return "\n".join(lines)


def format_divergence_detail(result: ComparisonResult) -> str:
    div = result.first_divergence
    if div is None:
        return f"[{result.scenario}] PASS: {result.compared_vblanks} VBlanks identical"
    lines = [
        f"[{result.scenario}] DIVERGENCE at aligned index {div.index} "
        f"(expected VBlank {div.expected_vblank}, actual VBlank {div.actual_vblank}): "
        f"domains={','.join(div.domains)}",
    ]
    for domain in div.domains:
        lines.append(
            f"  {domain:<11} expected={div.expected.value(domain)}  actual={div.actual.value(domain)}"
        )
    per_dom = ", ".join(
        f"{d}={f if f is not None else 'ok'}" for d, f in result.per_domain_first.items()
    )
    lines.append(f"  per-domain first divergence: {per_dom}")
    return "\n".join(lines)


def _stage_save_dir(mcr_path: Path, tmp_dir: Path) -> Path:
    save_dir = tmp_dir / "saves"
    save_dir.mkdir(parents=True, exist_ok=True)
    shutil.copy2(mcr_path, save_dir / "card1.mcr")
    return save_dir


def run_port_digest(
    port_bin: Path,
    disc: Path,
    vblanks: int,
    out_tsv: Path,
    *,
    mcr: Path | None = None,
    input_script: Path | None = None,
    vram_at: str | None = None,
    vram_out: Path | None = None,
    save_snapshot: Path | None = None,
    load_snapshot: Path | None = None,
    timeout_sec: int = 180,
) -> list[DigestRow]:
    with tempfile.TemporaryDirectory(prefix="bof3-lockstep-port-") as tmp:
        tmp_path = Path(tmp)
        env = os.environ.copy()
        env.setdefault("SDL_VIDEO_DRIVER", "offscreen")
        env["XDG_CONFIG_HOME"] = str(tmp_path / "xdg")
        env["XDG_DATA_HOME"] = str(tmp_path / "xdg")
        env.pop("BOF3_SAVE_DIR", None)
        if mcr is not None:
            env["BOF3_SAVE_DIR"] = str(_stage_save_dir(mcr, tmp_path))
        cmd = [
            str(port_bin),
            "--disc",
            str(disc),
            "--vanilla",
            "--headless",
            "--mute-audio",
            "--frames",
            str(vblanks),
            "--out",
            str(tmp_path / "obs"),
            "--digest-log",
            str(out_tsv),
        ]
        if input_script is not None:
            cmd.extend(["--input", str(input_script)])
        if vram_at and vram_out is not None:
            cmd.extend(["--dump-vram", vram_at, str(vram_out)])
        if save_snapshot is not None:
            cmd.extend(["--save-snapshot", str(save_snapshot)])
        if load_snapshot is not None:
            cmd.extend(["--load-snapshot", str(load_snapshot)])
        subprocess.run(cmd, env=env, check=True, timeout=timeout_sec)
    return parse_digest_log(out_tsv)


def build_reference_bins(repo_root: Path = REPO_ROOT) -> Path:
    manifest = repo_root / "tools" / "reference" / "Cargo.toml"
    target_dir = repo_root / "build" / "reference"
    subprocess.run(
        [
            "cargo",
            "build",
            "-q",
            "--release",
            "--manifest-path",
            str(manifest),
            "--target-dir",
            str(target_dir),
        ],
        check=True,
    )
    return target_dir / "release"


def run_reference_digest(
    ref_dir: Path,
    disc: Path,
    vblanks: int,
    out_tsv: Path,
    *,
    mcr: Path | None = None,
    input_script: Path | None = None,
    timeout_sec: int = 300,
) -> list[DigestRow]:
    cmd = [
        str(ref_dir / "digest"),
        "--disc",
        str(disc),
        "--frames",
        str(vblanks),
        "--out",
        str(out_tsv),
    ]
    if mcr is not None:
        cmd.extend(["--mcr", str(mcr)])
    if input_script is not None:
        cmd.extend(["--input", str(input_script)])
    subprocess.run(cmd, check=True, timeout=timeout_sec)
    return parse_digest_log(out_tsv)


def checkpoint_file(pattern: Path, at: str) -> Path:
    return Path(str(pattern).replace("{}", at.replace("/", "_")))


def compare_vram(port_ppm: Path, ref_ppm: Path) -> list[str]:
    """Failures of the tolerant VRAM pixel-share comparison simulate.py also uses."""
    if not port_ppm.is_file() or not ref_ppm.is_file():
        return [f"missing dump {port_ppm.name if not port_ppm.is_file() else ref_ppm.name}"]
    failures: list[str] = []
    for rect, minimum in VRAM_RECTS:
        proc = subprocess.run(
            [
                sys.executable,
                str(REPO_ROOT / "tools" / "gen.py"),
                "compare",
                str(port_ppm),
                str(ref_ppm),
                "--rect",
                rect,
                "--min",
                minimum,
            ],
            capture_output=True,
            text=True,
            check=False,
        )
        if proc.returncode != 0:
            failures.append(f"rect {rect}: {proc.stdout.strip()} (need {minimum})")
    return failures


def _parse_domains(raw: str) -> tuple[str, ...]:
    chosen = tuple(part.strip() for part in raw.split(",") if part.strip())
    unknown = [d for d in chosen if d not in DOMAINS]
    if unknown:
        raise argparse.ArgumentTypeError(
            f"unknown domain(s): {', '.join(unknown)}; valid: {', '.join(DOMAINS)}"
        )
    if not chosen:
        raise argparse.ArgumentTypeError("at least one domain must be selected")
    return chosen


def _resolve_scenarios(args: argparse.Namespace) -> list[tuple[str, int]]:
    if args.frames is not None:
        return [(args.scenario_name or f"custom-{args.frames}", args.frames)]
    names = args.scenarios or ["boot"]
    out: list[tuple[str, int]] = []
    for name in names:
        if name not in SCENARIOS:
            raise SystemExit(
                f"unknown scenario '{name}'; choose from {', '.join(SCENARIOS)} or pass --frames N"
            )
        out.append((name, SCENARIOS[name]))
    return out


def _build_arg_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--mode",
        choices=("self", "save-state", "reference", "compare"),
        default="self",
        help="self: port vs port determinism; save-state: cross-process save/load determinism; "
        "reference: port vs psx-machine; compare: two TSV logs",
    )
    parser.add_argument(
        "--disc",
        type=Path,
        default=os.environ.get("BOF3_DISC") or None,
        help="Path to Breath of Fire III (USA).cue (default: $BOF3_DISC)",
    )
    parser.add_argument(
        "--skip-without-disc",
        action="store_true",
        help=f"Exit {SKIP_EXIT_CODE} instead of failing when no disc is given",
    )
    parser.add_argument(
        "--port-bin",
        type=Path,
        default=REPO_ROOT / "build" / "linux-x64" / "bof3",
        help="Path to bof3-decomp-port executable",
    )
    parser.add_argument(
        "--ref-dir",
        type=Path,
        help="Folder with prebuilt tools/reference binaries (auto-built if omitted)",
    )
    parser.add_argument(
        "--scenarios",
        nargs="+",
        help=f"Named scenarios to run ({', '.join(SCENARIOS)})",
    )
    parser.add_argument("--frames", type=int, help="Run this many VBlanks instead of --scenarios")
    parser.add_argument(
        "--snapshot-at",
        type=int,
        default=450,
        help="VBlank at which --mode save-state captures the snapshot (default: 450)",
    )
    parser.add_argument("--scenario-name", help="Label for custom --frames run")
    parser.add_argument(
        "--min-vblanks",
        type=int,
        default=1,
        help="Fail unless at least this many VBlanks were compared",
    )
    parser.add_argument("--mcr", type=Path, help="Memory card .mcr image to load into port 1")
    parser.add_argument(
        "--input", dest="input_script", type=Path, help="Input script file (VBlank presses)"
    )
    parser.add_argument(
        "--domains",
        type=_parse_domains,
        default=None,
        help=f"Comma-separated domains to compare (default: {','.join(DOMAINS)}; reference mode: "
        f"{','.join(REFERENCE_DOMAINS)})",
    )
    parser.add_argument(
        "--vblank-offset",
        type=int,
        default=0,
        help="VBlank alignment offset between expected and actual logs (self and compare modes)",
    )
    parser.add_argument(
        "--sync",
        default=DEFAULT_SYNC,
        help=f"Reference mode: event both runs align on (default: {DEFAULT_SYNC})",
    )
    parser.add_argument(
        "--checkpoints",
        default=DEFAULT_CHECKPOINTS,
        help=f"Reference mode: VBlank anchors for VRAM comparison (default: {DEFAULT_CHECKPOINTS})",
    )
    parser.add_argument("--baseline", type=Path, help="Baseline TSV log (for --mode compare)")
    parser.add_argument("--candidate", type=Path, help="Candidate TSV log (for --mode compare)")
    parser.add_argument("--out-dir", type=Path, help="Directory to keep generated logs and dumps")
    parser.add_argument("--timeout", type=int, default=300, help="Per-run timeout in seconds")
    return parser


def _run_compare_mode(args: argparse.Namespace) -> list[ComparisonResult]:
    if args.baseline is None or args.candidate is None:
        raise SystemExit("--mode compare requires --baseline and --candidate")
    expected = parse_digest_log(args.baseline)
    actual = parse_digest_log(args.candidate)
    label = args.scenario_name or f"{args.baseline.stem}-vs-{args.candidate.stem}"
    return [
        compare_digests(
            label,
            expected,
            actual,
            domains=args.domains or DOMAINS,
            vblank_offset=args.vblank_offset,
        )
    ]


def _run_reference_scenario(
    args: argparse.Namespace, ref_dir: Path, name: str, vblanks: int, log_root: Path
) -> tuple[ComparisonResult, list[str]]:
    if args.input_script is not None and re.search(
        r"^\s*wait\s", args.input_script.read_text("utf-8"), re.M
    ):
        raise SystemExit("reference mode needs absolute presses; the reference sees no images")
    port_ppm = log_root / f"{name}.port-{{}}.ppm"
    ref_ppm = log_root / f"{name}.ref-{{}}.ppm"
    rows = run_port_digest(
        args.port_bin,
        args.disc,
        vblanks,
        log_root / f"{name}.port.tsv",
        mcr=args.mcr,
        input_script=args.input_script,
        vram_at=args.checkpoints,
        vram_out=port_ppm,
        timeout_sec=args.timeout,
    )
    ref_rows = run_reference_digest(
        ref_dir,
        args.disc,
        vblanks,
        log_root / f"{name}.ref.tsv",
        mcr=args.mcr,
        input_script=args.input_script,
        timeout_sec=args.timeout,
    )
    presses = args.input_script.read_text("utf-8").split() if args.input_script else []
    subprocess.run(
        [str(ref_dir / "bof3-reference"), str(args.disc), args.checkpoints, str(ref_ppm), *presses],
        check=True,
        timeout=args.timeout,
    )
    port_event = event_vblank(rows, args.sync)
    ref_event = event_vblank(ref_rows, args.sync)
    failures: list[str] = []
    if port_event is None or ref_event is None:
        failures.append(f"{args.sync} not reached (port {port_event}, reference {ref_event})")
        offset = 0
    else:
        offset = port_event - ref_event
        ref_rows = [r for r in ref_rows if r.vblank >= ref_event]
        rows = [r for r in rows if r.vblank >= port_event]
    for at in args.checkpoints.split(","):
        failures.extend(
            f"VRAM at {at}: {f}"
            for f in compare_vram(checkpoint_file(port_ppm, at), checkpoint_file(ref_ppm, at))
        )
    result = compare_digests(name, ref_rows, rows, domains=args.domains or REFERENCE_DOMAINS)
    return ComparisonResult(
        scenario=result.scenario,
        compared_vblanks=result.compared_vblanks,
        expected_count=result.expected_count,
        actual_count=result.actual_count,
        vblank_offset=offset,
        first_divergence=result.first_divergence,
        per_domain_first=result.per_domain_first,
    ), failures


def _run_save_state_scenario(
    args: argparse.Namespace, name: str, vblanks: int, log_root: Path
) -> tuple[ComparisonResult, list[str]]:
    snap_at = args.snapshot_at
    snap_a = log_root / f"{name}.snap-a.b3s"
    snap_b = log_root / f"{name}.snap-b.b3s"
    rows_ref = run_port_digest(
        args.port_bin,
        args.disc,
        vblanks,
        log_root / f"{name}.ref.tsv",
        mcr=args.mcr,
        input_script=args.input_script,
        timeout_sec=args.timeout,
    )
    run_port_digest(
        args.port_bin,
        args.disc,
        snap_at,
        log_root / f"{name}.snap-a.tsv",
        mcr=args.mcr,
        input_script=args.input_script,
        save_snapshot=snap_a,
        timeout_sec=args.timeout,
    )
    run_port_digest(
        args.port_bin,
        args.disc,
        snap_at,
        log_root / f"{name}.snap-b.tsv",
        mcr=args.mcr,
        input_script=args.input_script,
        save_snapshot=snap_b,
        timeout_sec=args.timeout,
    )
    failures: list[str] = []
    if not snap_a.is_file() or not snap_b.is_file():
        failures.append("snapshot file was not written")
    elif snap_a.read_bytes() != snap_b.read_bytes():
        failures.append("snapshots from two separate processes differed in bytes")
    rows_resumed = run_port_digest(
        args.port_bin,
        args.disc,
        vblanks,
        log_root / f"{name}.resumed.tsv",
        mcr=args.mcr,
        input_script=args.input_script,
        load_snapshot=snap_a,
        timeout_sec=args.timeout,
    )
    ref_after = [r for r in rows_ref if r.vblank > snap_at]
    resumed_after = [r for r in rows_resumed if r.vblank > snap_at]
    result = compare_digests(
        name,
        ref_after,
        resumed_after,
        domains=args.domains or DOMAINS,
        vblank_offset=args.vblank_offset,
    )
    return result, failures


def _run_live_mode(args: argparse.Namespace) -> tuple[list[ComparisonResult], list[str]]:
    scenarios = _resolve_scenarios(args)
    ref_dir = (args.ref_dir or build_reference_bins()) if args.mode == "reference" else None
    results: list[ComparisonResult] = []
    failures: list[str] = []
    with tempfile.TemporaryDirectory(prefix="bof3-lockstep-logs-") as tmp:
        log_root = args.out_dir or Path(tmp)
        log_root.mkdir(parents=True, exist_ok=True)
        for name, vblanks in scenarios:
            if ref_dir is not None:
                result, problems = _run_reference_scenario(args, ref_dir, name, vblanks, log_root)
                results.append(result)
                failures.extend(f"[{name}] {p}" for p in problems)
                continue
            if args.mode == "save-state":
                result, problems = _run_save_state_scenario(args, name, vblanks, log_root)
                results.append(result)
                failures.extend(f"[{name}] {p}" for p in problems)
                continue
            rows_a, rows_b = (
                run_port_digest(
                    args.port_bin,
                    args.disc,
                    vblanks,
                    log_root / f"{name}.port-{run}.tsv",
                    mcr=args.mcr,
                    input_script=args.input_script,
                    timeout_sec=args.timeout,
                )
                for run in ("a", "b")
            )
            results.append(
                compare_digests(
                    name,
                    rows_a,
                    rows_b,
                    domains=args.domains or DOMAINS,
                    vblank_offset=args.vblank_offset,
                )
            )
    return results, failures


def main(argv: Sequence[str] | None = None) -> int:
    parser = _build_arg_parser()
    args = parser.parse_args(argv)
    failures: list[str] = []
    if args.mode == "compare":
        results = _run_compare_mode(args)
    elif args.disc is None or not Path(args.disc).exists():
        if args.skip_without_disc:
            print("skipped: no disc (set BOF3_DISC or pass --disc)")
            return SKIP_EXIT_CODE
        raise SystemExit(f"--mode {args.mode} requires --disc <path> or BOF3_DISC")
    else:
        results, failures = _run_live_mode(args)
    print(format_summary_table(results))
    for res in results:
        if not res.passed:
            print(format_divergence_detail(res))
        if res.compared_vblanks < args.min_vblanks:
            failures.append(
                f"[{res.scenario}] compared {res.compared_vblanks} VBlanks, need {args.min_vblanks}"
            )
    for failure in failures:
        print(failure)
    return 0 if all(res.passed for res in results) and not failures else 1


if __name__ == "__main__":
    sys.exit(main())
