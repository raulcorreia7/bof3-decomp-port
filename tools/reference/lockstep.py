#!/usr/bin/env python3
"""Lockstep 5-domain per-VBlank digest parity & first-diverging-VBlank bisection harness.

Runs `bof3` (with `--headless --frames N --digest-log ...`) and optionally the reference
PS1 interpreter (`tools/reference` `digest` binary backed by `bof3-player`'s `psx-machine`)
across a scenario corpus, compares all 5 hardware state domains (`ram`, `scratchpad`,
`vram`, `spu_ram`, `audio_pcm`) per VBlank, and bisects the exact first-diverging VBlank.
"""

from __future__ import annotations

import argparse
import os
import shutil
import subprocess
import sys
import tempfile
from collections.abc import Sequence
from dataclasses import dataclass
from pathlib import Path

DOMAINS: tuple[str, ...] = ("ram", "scratchpad", "vram", "spu_ram", "audio_pcm")

SCENARIOS: dict[str, int] = {
    "boot": 120,
    "logo": 600,
    "title": 1920,
    "attract": 2400,
}

REPO_ROOT = Path(__file__).resolve().parents[2]


@dataclass(frozen=True)
class DigestRow:
    frame: int
    ram: str
    scratchpad: str
    vram: str
    spu_ram: str
    audio_pcm: str

    def value(self, domain: str) -> str:
        return getattr(self, domain)


@dataclass(frozen=True)
class Divergence:
    index: int
    expected_frame: int
    actual_frame: int
    domains: tuple[str, ...]
    expected: DigestRow
    actual: DigestRow


@dataclass(frozen=True)
class ComparisonResult:
    scenario: str
    compared_frames: int
    expected_count: int
    actual_count: int
    frame_offset: int
    first_divergence: Divergence | None
    per_domain_first: dict[str, int | None]

    @property
    def passed(self) -> bool:
        return self.compared_frames > 0 and self.first_divergence is None


def parse_digest_log(path: Path) -> list[DigestRow]:
    rows: list[DigestRow] = []
    with path.open(encoding="utf-8") as handle:
        for line_no, raw in enumerate(handle, start=1):
            text = raw.strip()
            if not text or text.startswith("#"):
                continue
            parts = text.split("\t")
            if line_no == 1 and parts[0] == "frame":
                continue
            if len(parts) != 6:
                raise ValueError(
                    f"{path}:{line_no}: expected 6 tab-separated columns, got {len(parts)}"
                )
            rows.append(
                DigestRow(
                    frame=int(parts[0]),
                    ram=parts[1].lower(),
                    scratchpad=parts[2].lower(),
                    vram=parts[3].lower(),
                    spu_ram=parts[4].lower(),
                    audio_pcm=parts[5].lower(),
                )
            )
    return rows


def _rows_equal(expected: DigestRow, actual: DigestRow, domains: Sequence[str]) -> bool:
    return all(expected.value(d) == actual.value(d) for d in domains)


def _differing_domains(
    expected: DigestRow, actual: DigestRow, domains: Sequence[str]
) -> tuple[str, ...]:
    return tuple(d for d in domains if expected.value(d) != actual.value(d))


def align_rows(
    expected: Sequence[DigestRow], actual: Sequence[DigestRow], frame_offset: int = 0
) -> tuple[Sequence[DigestRow], Sequence[DigestRow]]:
    """Align two digest series with an optional VBlank offset (positive skips leading actual rows)."""
    if frame_offset > 0:
        actual = actual[frame_offset:]
    elif frame_offset < 0:
        expected = expected[-frame_offset:]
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
    frame_offset: int = 0,
) -> ComparisonResult:
    aligned_exp, aligned_act = align_rows(expected, actual, frame_offset=frame_offset)
    compared = len(aligned_exp)
    first_idx = bisect_first_divergence(aligned_exp, aligned_act, domains=domains)
    first_div: Divergence | None = None
    if first_idx is not None:
        exp_row = aligned_exp[first_idx]
        act_row = aligned_act[first_idx]
        first_div = Divergence(
            index=first_idx,
            expected_frame=exp_row.frame,
            actual_frame=act_row.frame,
            domains=_differing_domains(exp_row, act_row, domains),
            expected=exp_row,
            actual=act_row,
        )

    per_domain: dict[str, int | None] = {}
    for domain in domains:
        idx = bisect_first_divergence(aligned_exp, aligned_act, domains=(domain,))
        per_domain[domain] = aligned_act[idx].frame if idx is not None else None

    return ComparisonResult(
        scenario=scenario,
        compared_frames=compared,
        expected_count=len(expected),
        actual_count=len(actual),
        frame_offset=frame_offset,
        first_divergence=first_div,
        per_domain_first=per_domain,
    )


def format_summary_table(results: Sequence[ComparisonResult]) -> str:
    header = (
        f"{'Scenario':<14} {'Frames':>7} {'Offset':>6} {'Status':<6} "
        f"{'First Div Frame':>15}  {'Diverged Domains'}"
    )
    sep = "-" * len(header)
    lines = [header, sep]
    for res in results:
        status = "PASS" if res.passed else "FAIL"
        if res.first_divergence is None:
            div_frame = "-"
            div_domains = "-" if res.compared_frames > 0 else "no frames"
        else:
            div_frame = str(res.first_divergence.actual_frame)
            div_domains = ",".join(res.first_divergence.domains)
        lines.append(
            f"{res.scenario:<14} {res.compared_frames:>7d} {res.frame_offset:>+6d} "
            f"{status:<6} {div_frame:>15}  {div_domains}"
        )
    return "\n".join(lines)


def format_divergence_detail(result: ComparisonResult) -> str:
    div = result.first_divergence
    if div is None:
        return f"[{result.scenario}] PASS: {result.compared_frames} VBlanks identical"
    lines = [
        f"[{result.scenario}] DIVERGENCE at aligned index {div.index} "
        f"(expected frame {div.expected_frame}, actual frame {div.actual_frame}): "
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
    frames: int,
    out_tsv: Path,
    *,
    mcr: Path | None = None,
    input_script: Path | None = None,
    timeout_sec: int = 180,
) -> list[DigestRow]:
    with tempfile.TemporaryDirectory(prefix="bof3-lockstep-port-") as tmp:
        tmp_path = Path(tmp)
        env = os.environ.copy()
        env.setdefault("SDL_VIDEO_DRIVER", "offscreen")
        env.setdefault("SDL_AUDIO_DRIVER", "dummy")
        if mcr is not None:
            env["BOF3_SAVE_DIR"] = str(_stage_save_dir(mcr, tmp_path))
        cmd = [
            str(port_bin),
            "--disc",
            str(disc),
            "--headless",
            "--frames",
            str(frames),
            "--out",
            str(tmp_path / "obs"),
            "--digest-log",
            str(out_tsv),
        ]
        if input_script is not None:
            cmd.extend(["--input", str(input_script)])
        subprocess.run(cmd, env=env, check=True, timeout=timeout_sec)
    return parse_digest_log(out_tsv)


def build_reference_digest_bin(repo_root: Path = REPO_ROOT) -> Path:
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
            "--bin",
            "digest",
        ],
        check=True,
    )
    return target_dir / "release" / "digest"


def run_reference_digest(
    ref_bin: Path,
    disc: Path,
    frames: int,
    out_tsv: Path,
    *,
    mcr: Path | None = None,
    input_script: Path | None = None,
    timeout_sec: int = 300,
) -> list[DigestRow]:
    cmd = [
        str(ref_bin),
        "--disc",
        str(disc),
        "--frames",
        str(frames),
        "--out",
        str(out_tsv),
    ]
    if mcr is not None:
        cmd.extend(["--mcr", str(mcr)])
    if input_script is not None:
        cmd.extend(["--input", str(input_script)])
    subprocess.run(cmd, check=True, timeout=timeout_sec)
    return parse_digest_log(out_tsv)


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
        choices=("self", "reference", "compare"),
        default="self",
        help="self: port vs port determinism; reference: port vs psx-machine; compare: two TSV logs",
    )
    parser.add_argument("--disc", type=Path, help="Path to Breath of Fire III (USA).cue")
    parser.add_argument(
        "--port-bin",
        type=Path,
        default=REPO_ROOT / "build" / "linux-i686" / "src" / "game" / "bof3",
        help="Path to bof3-decomp-port executable",
    )
    parser.add_argument(
        "--ref-bin",
        type=Path,
        help="Path to prebuilt tools/reference digest binary (auto-built if omitted)",
    )
    parser.add_argument(
        "--scenarios",
        nargs="+",
        help=f"Named scenarios to run ({', '.join(SCENARIOS)})",
    )
    parser.add_argument(
        "--frames", type=int, help="Run a custom frame count instead of --scenarios"
    )
    parser.add_argument("--scenario-name", help="Label for custom --frames run")
    parser.add_argument("--mcr", type=Path, help="Memory card .mcr image to load into port 1")
    parser.add_argument("--input", dest="input_script", type=Path, help="Input script file")
    parser.add_argument(
        "--domains",
        type=_parse_domains,
        default=DOMAINS,
        help=f"Comma-separated domains to compare (default: {','.join(DOMAINS)})",
    )
    parser.add_argument(
        "--frame-offset",
        type=int,
        default=0,
        help="VBlank alignment offset between expected and actual logs",
    )
    parser.add_argument("--baseline", type=Path, help="Baseline TSV log (for --mode compare)")
    parser.add_argument("--candidate", type=Path, help="Candidate TSV log (for --mode compare)")
    parser.add_argument("--out-dir", type=Path, help="Directory to keep generated TSV logs")
    parser.add_argument("--timeout", type=int, default=180, help="Per-run timeout in seconds")
    return parser


def _run_compare_mode(args: argparse.Namespace) -> list[ComparisonResult]:
    if args.baseline is None or args.candidate is None:
        raise SystemExit("--mode compare requires --baseline and --candidate")
    expected = parse_digest_log(args.baseline)
    actual = parse_digest_log(args.candidate)
    label = args.scenario_name or f"{args.baseline.stem}-vs-{args.candidate.stem}"
    return [
        compare_digests(
            label, expected, actual, domains=args.domains, frame_offset=args.frame_offset
        )
    ]


def _run_live_mode(args: argparse.Namespace) -> list[ComparisonResult]:
    if args.disc is None:
        raise SystemExit(f"--mode {args.mode} requires --disc <path>")
    scenarios = _resolve_scenarios(args)
    ref_bin: Path | None = None
    if args.mode == "reference":
        ref_bin = args.ref_bin or build_reference_digest_bin()

    results: list[ComparisonResult] = []
    with tempfile.TemporaryDirectory(prefix="bof3-lockstep-logs-") as tmp:
        log_root = args.out_dir or Path(tmp)
        log_root.mkdir(parents=True, exist_ok=True)
        for name, frames in scenarios:
            port_a = log_root / f"{name}.port-a.tsv"
            rows_a = run_port_digest(
                args.port_bin,
                args.disc,
                frames,
                port_a,
                mcr=args.mcr,
                input_script=args.input_script,
                timeout_sec=args.timeout,
            )
            if args.mode == "self":
                port_b = log_root / f"{name}.port-b.tsv"
                rows_b = run_port_digest(
                    args.port_bin,
                    args.disc,
                    frames,
                    port_b,
                    mcr=args.mcr,
                    input_script=args.input_script,
                    timeout_sec=args.timeout,
                )
                results.append(
                    compare_digests(
                        name, rows_a, rows_b, domains=args.domains, frame_offset=args.frame_offset
                    )
                )
            else:
                assert ref_bin is not None
                ref_tsv = log_root / f"{name}.ref.tsv"
                ref_rows = run_reference_digest(
                    ref_bin,
                    args.disc,
                    frames,
                    ref_tsv,
                    mcr=args.mcr,
                    input_script=args.input_script,
                    timeout_sec=args.timeout,
                )
                results.append(
                    compare_digests(
                        name,
                        ref_rows,
                        rows_a,
                        domains=args.domains,
                        frame_offset=args.frame_offset,
                    )
                )
    return results


def main(argv: Sequence[str] | None = None) -> int:
    parser = _build_arg_parser()
    args = parser.parse_args(argv)
    results = _run_compare_mode(args) if args.mode == "compare" else _run_live_mode(args)
    print(format_summary_table(results))
    for res in results:
        if not res.passed:
            print(format_divergence_detail(res))
    return 0 if all(res.passed for res in results) else 1


if __name__ == "__main__":
    sys.exit(main())
