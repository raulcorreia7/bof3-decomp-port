#!/usr/bin/env python3
"""Unified declarative TOML simulation runner (frontier, slice, soak, video, extreme sweeps).

Expands tests/sim/suite.toml permutations, runs cases in parallel across cores with isolated
XDG data/config directories, --vanilla and engine-level --mute-audio, and writes one result.json
per case with an exact replay command. Frames and shots count VBlanks; a shot may be an anchor
such as image:NAME+N or display:K+N. Also supports --case <id> --watch for live windowed playback with
rendering and audio enabled.
"""

from __future__ import annotations

import argparse
import concurrent.futures
import dataclasses
import fnmatch
import functools
import itertools
import json
import os
import re
import shlex
import shutil
import subprocess
import sys
import tempfile
import time
import tomllib
from dataclasses import asdict, dataclass, field
from pathlib import Path
from typing import Any

import route as routes
from media import (
    AudioMetrics,
    SceneDiff,
    ShotMetrics,
    analyze_audio,
    analyze_shot,
    compare_adjacent_shots,
    compare_vram_ppm,
)
from media import (
    wav_rms as _wav_rms,
)

REPO_ROOT = Path(__file__).resolve().parent.parent
DEFAULT_SUITE = REPO_ROOT / "tests/sim/suite.toml"
DEFAULT_BINARY = Path("build/linux-x64/bof3-enhanced")
DEFAULT_OUT = Path("build/simulate")

SANITIZER_MARKERS = (
    "ERROR: AddressSanitizer",
    "ERROR: LeakSanitizer",
    "runtime error:",
    "SUMMARY: AddressSanitizer",
    "SUMMARY: UndefinedBehaviorSanitizer",
)


@dataclass(frozen=True)
class SimCase:
    case_id: str
    base_id: str
    suite: str
    tier: str
    description: str
    needs: list[str]
    route: str
    kind: str
    start: str
    frames: int
    hang_timeout: int
    internal_res: int
    hud_mode: int
    headless: bool
    offscreen: bool
    unthrottled: bool
    mute_audio: bool
    snapshot: str | None
    save_mcr: str | None
    save_route: str | None
    save_frames: int
    until_image: str | None
    input_cfg: dict[str, Any]
    setup: dict[str, Any]
    expect: dict[str, Any]
    params: dict[str, Any] = field(default_factory=dict)


@dataclass(frozen=True)
class CaseResult:
    case_id: str
    suite: str
    status: str  # PASS, FAIL, SKIP
    exit_code: int
    elapsed_sec: float
    out_dir: str
    replay_cmd: str
    crash_bundle: str | None = None
    sanitizer_hit: bool = False
    shots: list[ShotMetrics] = field(default_factory=list)
    scene_diffs: list[SceneDiff] = field(default_factory=list)
    audio: AudioMetrics | None = None
    error: str | None = None


def expand_axis(value: Any) -> list[Any]:
    if isinstance(value, dict) and "range" in value:
        bounds = value["range"]
        if not isinstance(bounds, list) or len(bounds) not in (2, 3):
            raise ValueError(f"Invalid range axis: {value!r}")
        start = int(bounds[0])
        end = int(bounds[1])
        step = int(bounds[2]) if len(bounds) == 3 else 1
        return list(range(start, end + 1, step))
    if isinstance(value, list):
        return value
    return [value]


def _format_param_token(key: str, val: Any) -> str:
    body = "-".join(str(v) for v in val) if isinstance(val, list) else str(val)
    clean = re.sub(r"[^A-Za-z0-9._-]+", "_", body)
    return f"{key}-{clean}"


def _build_setup_dict(merged: dict[str, Any]) -> dict[str, Any]:
    setup: dict[str, Any] = {}
    for key in (
        "area",
        "area_x",
        "area_y",
        "area_facing",
        "scenario",
        "battle_group",
        "magic",
        "menu",
        "level",
        "zenny",
        "party",
        "lead",
        "inventory",
        "counters",
        "video_mode",
        "rng_seed",
    ):
        if key in merged and merged[key] is not None:
            setup[key] = merged[key]
    return setup


def expand_suite_toml(path: Path) -> list[SimCase]:
    data = tomllib.loads(path.read_text(encoding="utf-8"))
    defaults: dict[str, Any] = dict(data.get("defaults", {}))
    cases: list[SimCase] = []
    for raw in data.get("cases", []):
        base = {**defaults, **raw}
        permute: dict[str, Any] = dict(raw.get("permute", {}))
        keys = list(permute.keys())
        axes = [expand_axis(permute[k]) for k in keys]
        combos = list(itertools.product(*axes)) if keys else [()]
        for combo in combos:
            params = dict(zip(keys, combo, strict=True))
            merged = {**base, **params}
            input_cfg = dict(base.get("input", {}))
            if "seed" in params and input_cfg.get("policy") == "random":
                input_cfg["seed"] = params["seed"]
            elif "seed" in params and "rng_seed" not in merged:
                merged["rng_seed"] = params["seed"]
            suffix = (
                "__" + "__".join(_format_param_token(k, params[k]) for k in keys) if keys else ""
            )
            case_id = f"{base['id']}{suffix}"
            cases.append(
                SimCase(
                    case_id=case_id,
                    base_id=str(base["id"]),
                    suite=str(merged.get("suite", "default")),
                    tier=str(merged.get("tier", "long")),
                    description=str(merged.get("description", "")),
                    needs=[str(n) for n in merged.get("needs", ["disc"])],
                    route=str(merged.get("route", "")),
                    kind=str(merged.get("kind", "run")),
                    start=str(merged.get("start", "boot")),
                    frames=int(merged.get("frames", 300)),
                    hang_timeout=int(merged.get("hang_timeout", 20)),
                    internal_res=int(merged.get("internal_res", 1)),
                    hud_mode=int(merged.get("hud_mode", -1)),
                    headless=bool(merged.get("headless", True)),
                    offscreen=bool(merged.get("offscreen", False)),
                    unthrottled=bool(merged.get("unthrottled", False)),
                    mute_audio=bool(merged.get("mute_audio", True)),
                    snapshot=merged.get("snapshot"),
                    save_mcr=merged.get("save_mcr"),
                    save_route=merged.get("save_route"),
                    save_frames=int(merged.get("save_frames", 0)),
                    until_image=merged.get("until_image"),
                    input_cfg=input_cfg,
                    setup=_build_setup_dict(merged),
                    expect=dict(merged.get("expect", {})),
                    params=params,
                )
            )
    return cases


def auto_detect_disc(binary_path: Path) -> Path | None:
    for env_key in ("BOF3_DISC", "DISC", "BOF3_TREE"):
        value = os.environ.get(env_key, "").strip()
        if value:
            candidate = Path(value)
            if candidate.exists():
                return candidate
    search_dirs = [
        Path.cwd(),
        Path.cwd().parent,
        binary_path.resolve().parent,
        Path.cwd() / "discs",
        Path.cwd() / "roms",
        Path.cwd() / "data",
    ]
    seen: set[Path] = set()
    for directory in search_dirs:
        resolved = directory.resolve()
        if resolved in seen or not resolved.is_dir():
            continue
        seen.add(resolved)
        for pattern in ("*.cue", "*.iso", "*.chd"):
            matches = sorted(resolved.glob(pattern))
            if matches:
                return matches[0]
    return None


def write_sim_setup_toml(path: Path, setup: dict[str, Any]) -> None:
    lines: list[str] = []
    for key, val in setup.items():
        if isinstance(val, bool):
            lines.append(f"{key} = {'true' if val else 'false'}")
        elif isinstance(val, int):
            lines.append(f"{key} = {val}")
        elif isinstance(val, str):
            lines.append(f"{key} = {json.dumps(val)}")
        elif isinstance(val, list):
            items = ", ".join(str(int(v)) for v in val)
            lines.append(f"{key} = [{items}]")
    path.write_text("\n".join(lines) + "\n", encoding="utf-8")


def build_isolated_env(
    case_dir: Path, watch: bool, mcr_path: Path | None = None, *, collect: bool = False
) -> dict[str, str]:
    env = os.environ.copy()
    xdg = case_dir / "xdg"
    xdg.mkdir(parents=True, exist_ok=True)
    env["XDG_DATA_HOME"] = str(xdg)
    env["XDG_CONFIG_HOME"] = str(xdg)
    if collect:
        log_prefix = case_dir / "sanitizer.log"
        env["ASAN_OPTIONS"] = (
            f"detect_leaks=0:alloc_dealloc_mismatch=0:halt_on_error=0:log_path={log_prefix}"
        )
        env["UBSAN_OPTIONS"] = f"print_stacktrace=1:halt_on_error=0:log_path={log_prefix}"
    else:
        env.setdefault("ASAN_OPTIONS", "detect_leaks=0")
        env.setdefault("UBSAN_OPTIONS", "print_stacktrace=1:halt_on_error=1")
    if not watch:
        env["SDL_VIDEO_DRIVER"] = "offscreen"
        env["SDL_AUDIO_DRIVER"] = "dummy"
    if mcr_path is not None:
        save_dir = case_dir / "saves"
        save_dir.mkdir(parents=True, exist_ok=True)
        shutil.copy2(mcr_path, save_dir / "card1.mcr")
        env["BOF3_SAVE_DIR"] = str(save_dir)
    return env


def collect_sanitizer_findings(case_dir: Path) -> list[dict[str, object]]:
    findings: dict[tuple[str, str, str], dict[str, object]] = {}
    log_files = list(sorted(case_dir.glob("sanitizer.log*")))
    for extra in (case_dir / "obs" / "log.txt", case_dir / "run.log"):
        if extra.is_file():
            log_files.append(extra)
    for log_path in log_files:
        lines = log_path.read_text(encoding="utf-8", errors="replace").splitlines()
        i = 0
        while i < len(lines):
            line = lines[i]
            if ": runtime error: " in line:
                loc, msg = line.split(": runtime error: ", 1)
                frame = ""
                j = i + 1
                while j < len(lines) and j < i + 8:
                    if "#0 " in lines[j]:
                        frame = lines[j].strip()
                        break
                    j += 1
                key = ("UBSan", loc.strip(), msg.strip())
                rec = findings.setdefault(
                    key,
                    {
                        "tool": "UBSan",
                        "loc": loc.strip(),
                        "msg": msg.strip(),
                        "frame": frame,
                        "count": 0,
                    },
                )
                rec["count"] = int(rec["count"]) + 1
            elif "ERROR: AddressSanitizer: " in line:
                kind = line.split("ERROR: AddressSanitizer: ", 1)[1].split(" on ", 1)[0].strip()
                frame = ""
                obj = ""
                j = i + 1
                while j < len(lines) and j < i + 30:
                    if not frame and "#0 " in lines[j]:
                        frame = lines[j].strip()
                    if "SUMMARY: AddressSanitizer:" in lines[j]:
                        obj = lines[j].strip()
                        break
                    if "located " in lines[j] and "variable" in lines[j]:
                        obj = lines[j].strip()
                    j += 1
                key = ("ASan", frame or kind, obj or kind)
                rec = findings.setdefault(
                    key, {"tool": "ASan", "loc": frame, "msg": kind, "object": obj, "count": 0}
                )
                rec["count"] = int(rec["count"]) + 1
            i += 1
    out = sorted(findings.values(), key=lambda r: (-int(r["count"]), str(r["tool"]), str(r["loc"])))
    (case_dir / "sanitizer-summary.json").write_text(
        json.dumps(out, indent=2) + "\n", encoding="utf-8"
    )
    return out


def format_replay_cmd(cmd: list[str], xdg_dir: Path, watch: bool) -> str:
    prefix = [
        f"XDG_DATA_HOME={shlex.quote(str(xdg_dir))}",
        f"XDG_CONFIG_HOME={shlex.quote(str(xdg_dir))}",
    ]
    if not watch:
        prefix.append("SDL_VIDEO_DRIVER=offscreen")
        prefix.append("SDL_AUDIO_DRIVER=dummy")
    return " ".join(prefix + [shlex.quote(c) for c in cmd])


@functools.cache
def load_route(name: str) -> routes.Route | None:
    return routes.load(routes.ROUTES_DIR / f"{name}.txt") if name else None


def case_checks(case: SimCase, kind: str) -> list[routes.Check]:
    route = load_route(case.route)
    return [c for c in route.checks if c.kind == kind] if route else []


def distinct_at(checks: list[routes.Check]) -> list[str]:
    return list(dict.fromkeys(c.at for c in checks))


def _build_base_cmd(
    binary: Path,
    disc: Path,
    work_dir: Path,
    *,
    extra_args: list[str] | None = None,
    snapshot: Path | None = None,
    input_path: Path | None = None,
    frames: int = 0,
    headless: bool = False,
    mute_audio: bool = False,
    report: Path | None = None,
) -> list[str]:
    obs_dir = work_dir / "obs"
    obs_dir.mkdir(parents=True, exist_ok=True)
    cmd = [str(binary), "--disc", str(disc), "--vanilla", *(extra_args or [])]
    if snapshot is not None:
        cmd.extend(["--load-snapshot", str(snapshot)])
    if headless:
        cmd.append("--headless")
    if mute_audio:
        cmd.append("--mute-audio")
    if frames > 0:
        cmd.extend(["--frames", str(frames)])
    if input_path is not None:
        cmd.extend(["--input", str(input_path)])
    cmd.extend(["--out", str(obs_dir), "--crash-dir", str(work_dir / "crashes")])
    if report is not None:
        cmd.extend(["--report", str(report)])
    return cmd


def _append_mode_args(cmd: list[str], case: SimCase, *, watch: bool) -> None:
    if not watch:
        if case.headless:
            cmd.append("--headless")
        elif case.offscreen:
            cmd.append("--offscreen")
        if case.unthrottled:
            cmd.append("--unthrottled")
        if case.mute_audio:
            cmd.append("--mute-audio")
        if case.hang_timeout >= 0:
            cmd.extend(["--hang-timeout", str(case.hang_timeout)])
    cmd.extend(["--internal-res", str(case.internal_res)])
    if case.hud_mode >= 0:
        cmd.extend(["--hud-mode", str(case.hud_mode)])
    if case.frames > 0:
        cmd.extend(["--frames", str(case.frames)])
    if case.until_image:
        cmd.extend(["--until", f"image:{case.until_image}"])


def _append_input_args(cmd: list[str], case: SimCase, case_dir: Path) -> None:
    route = load_route(case.route)
    if route:
        flat = case_dir / "route.txt"
        flat.write_text(route.flat, encoding="utf-8")
        cmd.extend(["--input", str(flat)])
    elif case.input_cfg.get("policy") == "random":
        cmd.extend(["--seed", str(int(case.input_cfg.get("seed", 1)))])


def build_case_command(
    case: SimCase,
    binary: Path,
    disc: Path,
    case_dir: Path,
    *,
    watch: bool,
    snapshot_override: Path | None,
) -> tuple[list[str], Path | None]:
    route = load_route(case.route)
    requires_args = [routes.REQUIRES[name] for name in (route.requires if route else [])]
    snap_path = snapshot_override if case.start == "snapshot" and snapshot_override else None
    if snap_path is None and case.snapshot:
        snap_path = Path(case.snapshot)
    cmd = _build_base_cmd(binary, disc, case_dir, extra_args=requires_args, snapshot=snap_path)
    _append_mode_args(cmd, case, watch=watch)

    if case.setup:
        setup_path = case_dir / "sim_setup.toml"
        write_sim_setup_toml(setup_path, case.setup)
        cmd.extend(["--sim-setup", str(setup_path)])

    _append_input_args(cmd, case, case_dir)
    shots = distinct_at(case_checks(case, "shot"))
    if shots:
        cmd.extend(["--shot", ",".join(shots)])
    compares = distinct_at(case_checks(case, "compare"))
    if compares:
        cmd.extend(["--dump-vram", ",".join(compares), str(case_dir / "vram_{}.ppm")])
    audio_path: Path | None = None
    if case_checks(case, "digest") and not watch:
        audio_path = case_dir / "audio.wav"
        cmd.extend(["--audio-out", str(audio_path)])
    return cmd, audio_path


def _run_no_disc_case(case: SimCase, binary: Path, case_dir: Path) -> CaseResult:
    empty = case_dir / "empty"
    empty.mkdir(parents=True, exist_ok=True)
    env = build_isolated_env(case_dir, watch=False)
    cmd = [str(binary), "--vanilla", "--mute-audio"]
    t0 = time.monotonic()
    proc = subprocess.run(cmd, cwd=empty, env=env, capture_output=True, text=True, check=False)
    elapsed = round(time.monotonic() - t0, 3)
    expected = int(case.expect.get("exit_code", 2))
    ok = proc.returncode == expected
    return CaseResult(
        case_id=case.case_id,
        suite=case.suite,
        status="PASS" if ok else "FAIL",
        exit_code=proc.returncode,
        elapsed_sec=elapsed,
        out_dir=str(case_dir),
        replay_cmd=format_replay_cmd(cmd, case_dir / "xdg", watch=False),
        error=None if ok else f"expected exit {expected}, got {proc.returncode}",
    )


def _read_digest_rows(path: Path) -> list[list[str]]:
    rows = [line.rstrip("\n").split("\t") for line in path.read_text(encoding="utf-8").splitlines()]
    return rows[1:]


def _vblanks_per_tick(run_dir: Path) -> dict[str, int]:
    report = json.loads((run_dir / "obs" / "report.json").read_text(encoding="utf-8"))
    return report["frametime"]["vblanks_per_tick"]


def _turbo_mismatch(base_dir: Path, turbo_dir: Path, speed: int) -> str | None:
    if set(_vblanks_per_tick(turbo_dir)) != {str(speed)}:
        return f"VBlanks per tick {_vblanks_per_tick(turbo_dir)}, expected only {speed}"
    base = _read_digest_rows(base_dir / "digest.log")
    turbo = _read_digest_rows(turbo_dir / "digest.log")
    if len(base) != len(turbo):
        return f"digest rows {len(base)} vs {len(turbo)}"
    empty_vram = "0" * 16
    for b, t in zip(base, turbo, strict=True):
        if b[:3] + b[4:] != t[:3] + t[4:]:
            return f"state digest differs at VBlank {b[0]}"
        if t[3] != empty_vram and b[3] != t[3]:
            return f"VRAM digest differs at VBlank {b[0]}"
    if (base_dir / "audio.wav").read_bytes() != (turbo_dir / "audio.wav").read_bytes():
        return "recorded audio differs"
    return None


def _run_turbo_equivalence_case(
    case: SimCase, binary: Path, disc: Path, case_dir: Path
) -> CaseResult:
    env = build_isolated_env(case_dir, watch=False)
    speeds = [int(v) for v in case.expect.get("speeds", [2, 4, 8])]
    t0 = time.monotonic()
    replay = ""
    error: str | None = None
    for speed in [1, *speeds]:
        run_dir = case_dir / f"turbo-{speed}"
        run_dir.mkdir(parents=True, exist_ok=True)
        cmd = [
            str(binary),
            "--headless",
            "--turbo",
            str(speed),
            "--frames",
            str(case.frames),
            "--digest-log",
            str(run_dir / "digest.log"),
            "--audio-out",
            str(run_dir / "audio.wav"),
            "--out",
            str(run_dir / "obs"),
            "--disc",
            str(disc),
        ]
        replay = format_replay_cmd(cmd, case_dir / "xdg", watch=False)
        proc = subprocess.run(
            cmd, env=env, capture_output=True, text=True, check=False, timeout=300
        )
        if proc.returncode != 0:
            error = f"turbo {speed} exited {proc.returncode}"
            break
        if speed == 1:
            if _wav_rms(run_dir / "audio.wav") <= 0.0:
                error = "baseline audio is silent"
                break
            continue
        error = _turbo_mismatch(case_dir / "turbo-1", run_dir, speed)
        if error is not None:
            error = f"turbo {speed}: {error}"
            break
    return CaseResult(
        case_id=case.case_id,
        suite=case.suite,
        status="PASS" if error is None else "FAIL",
        exit_code=0 if error is None else 1,
        elapsed_sec=round(time.monotonic() - t0, 3),
        out_dir=str(case_dir),
        replay_cmd=replay,
        error=error,
    )


def _run_turbo_paced_case(case: SimCase, binary: Path, disc: Path, case_dir: Path) -> CaseResult:
    env = build_isolated_env(case_dir, watch=False)
    speed = int(case.expect.get("speed", 4))
    min_ratio = float(case.expect.get("min_ratio", 3.5))
    t0 = time.monotonic()
    replay = ""
    error: str | None = None
    rates: dict[int, float] = {}
    for factor in (1, speed):
        run_dir = case_dir / f"paced-{factor}x"
        run_dir.mkdir(parents=True, exist_ok=True)
        cmd = [
            str(binary),
            "--offscreen",
            "--mute-audio",
            "--frames",
            str(case.frames),
            "--out",
            str(run_dir / "obs"),
            "--disc",
            str(disc),
        ]
        if factor > 1:
            cmd.extend(["--turbo", str(factor)])
        replay = format_replay_cmd(cmd, case_dir / "xdg", watch=False)
        run_t0 = time.monotonic()
        proc = subprocess.run(
            cmd, env=env, capture_output=True, text=True, check=False, timeout=120
        )
        run_dt = time.monotonic() - run_t0
        if proc.returncode != 0:
            error = f"paced {factor}x exited {proc.returncode}"
            break
        vpt = _vblanks_per_tick(run_dir)
        if factor > 1 and int(vpt.get(str(factor), 0)) == 0:
            error = f"paced {factor}x did not batch {factor} VBlanks/present: {vpt}"
            break
        rates[factor] = case.frames / max(run_dt, 1e-6)
    if error is None:
        ratio = rates[speed] / max(rates[1], 1e-6)
        if ratio <= min_ratio:
            error = (
                f"paced {speed}x/1x ratio {ratio:.2f}x <= {min_ratio:.2f}x "
                f"({rates[speed]:.1f} vs {rates[1]:.1f} VBlanks/s)"
            )
    return CaseResult(
        case_id=case.case_id,
        suite=case.suite,
        status="PASS" if error is None else "FAIL",
        exit_code=0 if error is None else 1,
        elapsed_sec=round(time.monotonic() - t0, 3),
        out_dir=str(case_dir),
        replay_cmd=replay,
        error=error,
    )


def _run_golden_log_case(case: SimCase, binary: Path, disc: Path, case_dir: Path) -> CaseResult:
    log_path = case_dir / "quiet.log"
    out_dir = case_dir / "obs"
    cmd = [
        str(binary),
        "--vanilla",
        "--headless",
        "--mute-audio",
        "--frames",
        str(case.frames),
        "--log-file",
        str(log_path),
        "--out",
        str(out_dir),
        "--disc",
        str(disc),
    ]
    env = build_isolated_env(case_dir, watch=False)
    t0 = time.monotonic()
    proc = subprocess.run(cmd, env=env, capture_output=True, text=True, check=False, timeout=180)
    elapsed = round(time.monotonic() - t0, 3)
    replay = format_replay_cmd(cmd, case_dir / "xdg", watch=False)
    if proc.returncode != 0 or not log_path.is_file():
        return CaseResult(
            case.case_id,
            case.suite,
            "FAIL",
            proc.returncode,
            elapsed,
            str(case_dir),
            replay,
            error=f"exit {proc.returncode} or missing quiet.log",
        )
    raw = log_path.read_text(encoding="utf-8")
    norm_lines: list[str] = []
    for line in raw.splitlines():
        s = re.sub(r"^[0-9:.]{12}  ", "", line)
        s = re.sub(r"disc image .*?\.(?:cue|iso|chd|bin)", "disc image PATH", s)
        s = re.sub(r"driver [a-z0-9_]+", "driver NAME", s)
        s = re.sub(r"[0-9]+(\.[0-9]+)?", "N", s)
        norm_lines.append(s)
    golden = REPO_ROOT / str(case.expect.get("golden_log", "tests/golden/start.log"))
    expected = golden.read_text(encoding="utf-8").splitlines()
    if norm_lines != expected:
        return CaseResult(
            case.case_id,
            case.suite,
            "FAIL",
            proc.returncode,
            elapsed,
            str(case_dir),
            replay,
            error="normalized Info log differs from golden file",
        )
    late = 0
    recording = False
    for line in raw.splitlines():
        if " ready in " in line:
            recording = True
            continue
        if "frames reached" in line:
            recording = False
            continue
        if recording:
            late += 1
    if late > 0:
        return CaseResult(
            case.case_id,
            case.suite,
            "FAIL",
            proc.returncode,
            elapsed,
            str(case_dir),
            replay,
            error=f"{late} log lines emitted after ready",
        )
    return CaseResult(case.case_id, case.suite, "PASS", 0, elapsed, str(case_dir), replay)


def dump_file(pattern: str, at: str) -> Path:
    return Path(pattern.replace("{}", at.replace("/", "_")))


def ensure_reference_ppm(disc: Path, name: str, at: str) -> Path:
    ref_dir = REPO_ROOT / "build/reference"
    pattern = str(ref_dir / f"{name}_{{}}.ppm")
    ref_ppm = dump_file(pattern, at)
    if ref_ppm.is_file():
        return ref_ppm
    ref_dir.mkdir(parents=True, exist_ok=True)
    manifest = REPO_ROOT / "tools/reference/Cargo.toml"
    subprocess.run(
        ["cargo", "build", "-q", "--release", "--manifest-path", str(manifest)]
        + ["--target-dir", str(ref_dir)],
        check=True,
    )
    subprocess.run([str(ref_dir / "release/bof3-reference"), str(disc), at, pattern], check=True)
    return ref_ppm


COMPARE_RECTS = {
    "display": ("0,0,320,240", "0,240,320,240"),
    "textures": ("320,0,704,512",),
}


def check_compare(check: routes.Check, disc: Path, case_dir: Path) -> str | None:
    target, name = check.args[0], check.args[3]
    minimum = check.args[5]
    ppm = dump_file(str(case_dir / "vram_{}.ppm"), check.at)
    if not ppm.is_file():
        return f"expected a VRAM dump at {check.at}; none was written"
    ref = ensure_reference_ppm(disc, name, check.at)
    for rect in COMPARE_RECTS[target]:
        try:
            share, summary = compare_vram_ppm(ppm, ref, rect)
        except (OSError, ValueError) as exc:
            return (
                f"expected {target} {rect} to match reference {name} at least {minimum}; saw {exc}"
            )
        if share < float(minimum):
            return f"expected {target} {rect} to match reference {name} at least {minimum}; saw {summary}"
    return None


def missing_need(case: SimCase, disc: Path | None, snapshot: Path | None) -> str | None:
    reasons = {
        "disc": (disc is None, "needs a disc image (set BOF3_DISC or pass --disc)"),
        "tree": (
            not os.environ.get("BOF3_TREE", "").strip(),
            "needs BOF3_TREE (an extracted tree)",
        ),
        "snapshot": (
            snapshot is None and not case.snapshot,
            "needs a start snapshot (pass --snapshot PATH)",
        ),
        "cargo": (shutil.which("cargo") is None, "needs cargo to build the reference renderer"),
    }
    for need in case.needs:
        missing, reason = reasons[need]
        if missing:
            return reason
    return None


def prepare_save_checkpoint(
    save_route: str,
    save_frames: int,
    binary: Path,
    disc: Path,
    out_root: Path,
    *,
    timeout_sec: int = 300,
    collect: bool = False,
) -> tuple[Path | None, str | None]:
    ckpt_dir = out_root / "_checkpoints" / save_route
    save_dir = ckpt_dir / "saves"
    if save_dir.exists():
        shutil.rmtree(save_dir)
    save_dir.mkdir(parents=True, exist_ok=True)
    route = load_route(save_route)
    if route is None:
        return None, f"save_route {save_route!r} not found"
    flat = ckpt_dir / "route.txt"
    flat.write_text(route.flat, encoding="utf-8")
    requires_args = [routes.REQUIRES[name] for name in route.requires]
    cmd = _build_base_cmd(
        binary,
        disc,
        ckpt_dir,
        extra_args=requires_args,
        input_path=flat,
        frames=save_frames or 65000,
        headless=True,
        mute_audio=True,
    )
    env = build_isolated_env(ckpt_dir, watch=False, collect=collect)
    env["BOF3_SAVE_DIR"] = str(save_dir)
    try:
        proc = subprocess.run(
            cmd, env=env, capture_output=True, text=True, check=False, timeout=timeout_sec
        )
    except subprocess.TimeoutExpired:
        return None, f"save_route {save_route!r} timed out after {timeout_sec}s"
    combined = (proc.stdout or "") + "\n" + (proc.stderr or "")
    game_log = ckpt_dir / "obs" / "log.txt"
    if game_log.is_file():
        combined += "\n" + game_log.read_text(encoding="utf-8", errors="replace")
    (ckpt_dir / "run.log").write_text(combined, encoding="utf-8")
    if proc.returncode != 0:
        return (
            None,
            f"save_route {save_route!r} exited {proc.returncode} (log {ckpt_dir / 'run.log'})",
        )
    if not collect and any(marker in combined for marker in SANITIZER_MARKERS):
        return None, f"save_route {save_route!r} hit sanitizer (log {ckpt_dir / 'run.log'})"
    if ROUTE_FAILURE.search(combined):
        return None, f"save_route {save_route!r} route failed (log {ckpt_dir / 'run.log'})"
    card = save_dir / "card1.mcr"
    if not card.is_file():
        return None, f"save_route {save_route!r} did not write {card}"
    return card, None


def prepare_all_checkpoints(
    selected: list[SimCase],
    binary: Path,
    disc: Path | None,
    out_root: Path,
    *,
    snapshot_override: Path | None = None,
    timeout_sec: int = 300,
    collect: bool = False,
) -> dict[tuple[str, int], tuple[Path | None, str | None]]:
    checkpoints: dict[tuple[str, int], tuple[Path | None, str | None]] = {}
    if disc is None:
        return checkpoints
    for case in selected:
        if not case.save_route or missing_need(case, disc, snapshot_override) is not None:
            continue
        key = (case.save_route, case.save_frames)
        if key in checkpoints:
            continue
        print(f"[PREP] Generating checkpoint card from route {case.save_route}...")
        checkpoints[key] = prepare_save_checkpoint(
            case.save_route,
            case.save_frames,
            binary,
            disc,
            out_root,
            timeout_sec=timeout_sec,
            collect=collect,
        )
    return checkpoints


def run_case(
    case: SimCase,
    binary: Path,
    disc: Path | None,
    out_root: Path,
    *,
    watch: bool = False,
    snapshot_override: Path | None = None,
    timeout_sec: int = 300,
    collect: bool = False,
    checkpoint_mcr: Path | None = None,
    checkpoint_error: str | None = None,
) -> CaseResult:
    case_dir = out_root / case.case_id
    case_dir.mkdir(parents=True, exist_ok=True)
    image = disc
    if "tree" in case.needs and os.environ.get("BOF3_TREE", "").strip():
        disc = Path(os.environ["BOF3_TREE"])
    reason = missing_need(case, disc, snapshot_override)
    if reason:
        res = CaseResult(case.case_id, case.suite, "SKIP", 0, 0.0, str(case_dir), "", error=reason)
    elif case.kind == "no_disc":
        res = _run_no_disc_case(case, binary, case_dir)
    elif case.kind == "golden_log":
        res = _run_golden_log_case(case, binary, disc, case_dir)
    elif case.kind == "turbo_equivalence":
        res = _run_turbo_equivalence_case(case, binary, disc, case_dir)
    elif case.kind == "turbo_paced":
        res = _run_turbo_paced_case(case, binary, disc, case_dir)
    elif checkpoint_error:
        res = CaseResult(
            case.case_id, case.suite, "FAIL", 1, 0.0, str(case_dir), "", error=checkpoint_error
        )
    else:
        res = _run_standard_case(
            case,
            binary,
            disc,
            case_dir,
            image=image,
            watch=watch,
            snapshot_override=snapshot_override,
            timeout_sec=timeout_sec,
            collect=collect,
            checkpoint_mcr=checkpoint_mcr,
        )
    (case_dir / "result.json").write_text(
        json.dumps(asdict(res), indent=2) + "\n", encoding="utf-8"
    )
    return res


def read_report(path: Path) -> dict[str, Any]:
    try:
        return json.loads(path.read_text(encoding="utf-8"))
    except (OSError, ValueError):
        return {}


def shot_paths_from_report(report: dict[str, Any]) -> dict[str, Path]:
    shots = report.get("artifacts", {}).get("shots", [])
    return {str(s["at"]): Path(s["path"]) for s in shots}


def shot_problems(
    case: SimCase,
    shots: list[ShotMetrics],
    diffs: list[SceneDiff],
    named: dict[str, routes.Check],
) -> list[str]:
    problems = []
    for metrics in shots if case.expect.get("shots_not_black") else []:
        if not (metrics.valid_png and metrics.not_black):
            check = named[metrics.at]
            problems.append(
                f"shot {check.args[0]} ({check.line.where()}): "
                f"expected a lit frame; saw {metrics.error}"
            )
    for diff in diffs:
        if not diff.differ:
            first, second = named[diff.from_at], named[diff.to_at]
            problems.append(
                f"shots {first.args[0]} -> {second.args[0]} ({second.line.where()}): "
                f"expected the screen to change; saw {diff.error}"
            )
    return problems


ROUTE_FAILURE = re.compile(r'route failed at line (\d+) \(step "(.*)"\): (.*)')


def route_problems(
    case: SimCase, case_dir: Path, log: str, report: dict[str, Any], image: Path
) -> list[str]:
    route = load_route(case.route)
    if route is None:
        return []
    problems = []
    for match in ROUTE_FAILURE.finditer(log):
        line = route.source_line(int(match.group(1)))
        where = f'step "{match.group(2)}" ({line.where() if line else "?"})'
        wanted = " ".join(line.words) if line else "?"
        problems.append(f"{where}: expected `{wanted}` to finish; saw {match.group(3)}")
    loaded = [image["image"] for image in report.get("images", [])]
    for check in route.checks:
        where = f'step "{check.line.step}" ({check.line.where()})'
        if check.kind == "expect" and check.args[0] == "image" and check.args[1] not in loaded:
            seen = f"the last image loaded was {loaded[-1]}" if loaded else "no image loaded"
            problems.append(f"{where}: expected image {check.args[1]} loaded; saw {seen}")
        elif check.kind == "compare" and (message := check_compare(check, image, case_dir)):
            problems.append(f"{where}: {message}")
    return problems


def _run_standard_case(
    case: SimCase,
    binary: Path,
    disc: Path,
    case_dir: Path,
    *,
    image: Path,
    watch: bool,
    snapshot_override: Path | None,
    timeout_sec: int,
    collect: bool = False,
    checkpoint_mcr: Path | None = None,
) -> CaseResult:
    mcr_path = (
        checkpoint_mcr
        if checkpoint_mcr is not None
        else (Path(case.save_mcr) if case.save_mcr else None)
    )
    if mcr_path is not None and mcr_path.suffix == ".toml":
        gen_mcr = case_dir / "card1.mcr"
        subprocess.run(
            [str(binary), "--save-import", str(gen_mcr), str(mcr_path), "--slot", "1"],
            check=True,
            capture_output=True,
        )
        mcr_path = gen_mcr
    cmd, audio_path = build_case_command(
        case, binary, disc, case_dir, watch=watch, snapshot_override=snapshot_override
    )
    env = build_isolated_env(case_dir, watch=watch, mcr_path=mcr_path, collect=collect)
    replay = format_replay_cmd(cmd, case_dir / "xdg", watch=watch)
    t0 = time.monotonic()
    if watch:
        proc = subprocess.run(cmd, env=env, check=False)
        elapsed = round(time.monotonic() - t0, 3)
        ok = proc.returncode == 0
        return CaseResult(
            case.case_id,
            case.suite,
            "PASS" if ok else "FAIL",
            proc.returncode,
            elapsed,
            str(case_dir),
            replay,
        )
    try:
        proc = subprocess.run(
            cmd, env=env, capture_output=True, text=True, check=False, timeout=timeout_sec
        )
        stdout_text = proc.stdout or ""
        stderr_text = proc.stderr or ""
        rc = proc.returncode
        timed_out = False
    except subprocess.TimeoutExpired as exc:
        stdout_text = (
            (exc.stdout or b"").decode("utf-8", errors="replace")
            if isinstance(exc.stdout, bytes)
            else (exc.stdout or "")
        )
        stderr_text = (
            (exc.stderr or b"").decode("utf-8", errors="replace")
            if isinstance(exc.stderr, bytes)
            else (exc.stderr or "")
        )
        rc = -9
        timed_out = True
    elapsed = round(time.monotonic() - t0, 3)
    game_log = case_dir / "obs" / "log.txt"
    combined = stdout_text + "\n" + stderr_text
    if game_log.is_file():
        combined += "\n" + game_log.read_text(encoding="utf-8", errors="replace")
    (case_dir / "run.log").write_text(combined, encoding="utf-8")
    sanitizer_hit = any(marker in combined for marker in SANITIZER_MARKERS)
    crashes_dir = case_dir / "crashes"
    bundles = sorted(crashes_dir.glob("crash-*")) if crashes_dir.is_dir() else []
    crash_bundle = str(bundles[0]) if bundles else None

    shots: list[ShotMetrics] = []
    samples_by_frame: dict[str, list[tuple[int, int, int]] | None] = {}
    shot_checks = case_checks(case, "shot")
    shot_frames = distinct_at(shot_checks)
    shot_names = {c.at: c for c in shot_checks}
    report = read_report(case_dir / "obs" / "report.json")
    shot_paths = shot_paths_from_report(report)
    for at in shot_frames:
        metrics, samples = analyze_shot(at, shot_paths.get(at, case_dir / "obs" / f"shot-{at}"))
        shots.append(metrics)
        samples_by_frame[at] = samples
    diffs = (
        compare_adjacent_shots(shot_frames, samples_by_frame)
        if case.expect.get("shots_progress")
        else []
    )
    audio_metrics = analyze_audio(audio_path, case.expect.get("audio", {})) if audio_path else None

    errors: list[str] = []
    if timed_out:
        errors.append(f"timed out after {timeout_sec}s")
    if rc != 0 and not timed_out:
        errors.append(f"exit code {rc}")
    if collect:
        collected = collect_sanitizer_findings(case_dir)
        print(
            f"  [collect] {case.case_id}: {len(collected)} unique sanitizer class(es) -> {case_dir / 'sanitizer-summary.json'}"
        )
    if sanitizer_hit and not collect:
        errors.append("expect no crash: a sanitizer report was printed")
    if crash_bundle:
        errors.append(f"expect no crash: crash bundle {Path(crash_bundle).name}")
    errors.extend(route_problems(case, case_dir, combined, report, image))
    errors.extend(shot_problems(case, shots, diffs, shot_names))
    if audio_metrics is not None and not audio_metrics.passed:
        errors.append(f"digest audio: {audio_metrics.error}")
    max_wall_sec = case.expect.get("max_wall_sec")
    if max_wall_sec is not None and elapsed > float(max_wall_sec):
        errors.append(f"elapsed {elapsed:.3f}s exceeds budget {float(max_wall_sec):.3f}s")
    if errors:
        errors.append(f"screenshots {case_dir / 'obs'}; log {case_dir / 'run.log'}")

    return CaseResult(
        case_id=case.case_id,
        suite=case.suite,
        status="PASS" if not errors else "FAIL",
        exit_code=rc,
        elapsed_sec=elapsed,
        out_dir=str(case_dir),
        replay_cmd=replay,
        crash_bundle=crash_bundle,
        sanitizer_hit=sanitizer_hit,
        shots=shots,
        scene_diffs=diffs,
        audio=audio_metrics,
        error="\n    ".join(errors) if errors else None,
    )


def last_results(cases: list[SimCase], out_root: Path) -> str:
    seen: dict[str, int] = {}
    for case in cases:
        try:
            status = json.loads((out_root / case.case_id / "result.json").read_text("utf-8"))[
                "status"
            ]
        except (OSError, ValueError, KeyError):
            continue
        seen[status] = seen.get(status, 0) + 1
    return " ".join(f"{count} {status.lower()}" for status, count in sorted(seen.items())) or "-"


def print_case_table(cases: list[SimCase], out_root: Path) -> None:
    groups: dict[str, list[SimCase]] = {}
    for case in cases:
        groups.setdefault(case.base_id, []).append(case)
    rows = [
        (
            name,
            group[0].tier,
            str(len(group)),
            last_results(group, out_root),
            group[0].description,
        )
        for name, group in groups.items()
    ]
    heads = ("NAME", "TIER", "RUNS", "LAST", "WHAT IT PROVES")
    widths = [max(len(r[i]) for r in [heads, *rows]) for i in range(4)]
    for row in [heads, *rows]:
        print(
            "  ".join(cell.ljust(width) for cell, width in zip(row, widths, strict=False))
            + "  "
            + row[4]
        )


def filter_cases(
    cases: list[SimCase],
    suites: list[str] | None,
    case_patterns: list[str] | None,
    limit: int,
    tier: str = "all",
) -> list[SimCase]:
    selected = [c for c in cases if tier == "all" or c.tier == tier]
    if suites and "all" not in suites:
        suite_set = set(suites)
        selected = [c for c in selected if c.suite in suite_set]
    if case_patterns:
        selected = [
            c for c in selected if any(fnmatch.fnmatch(c.case_id, pat) for pat in case_patterns)
        ]
    if limit > 0:
        selected = selected[:limit]
    return selected


def build_parser() -> argparse.ArgumentParser:
    p = argparse.ArgumentParser(
        description="Run declarative TOML simulation suites and extreme permutations."
    )
    p.add_argument(
        "--suite-file",
        type=Path,
        default=DEFAULT_SUITE,
        help=f"Declarative TOML suite (default: {DEFAULT_SUITE})",
    )
    p.add_argument(
        "--suite",
        default="frontier",
        help="Comma-separated suite tags (frontier,slice,regress,video,soak,extreme,all)",
    )
    p.add_argument(
        "--case", action="append", default=None, help="Specific case ID or glob (repeatable)"
    )
    p.add_argument(
        "--watch",
        action="store_true",
        help="Run one selected case visibly with rendering and live audio on",
    )
    p.add_argument("--list", action="store_true", help="List the cases with tier and last result")
    p.add_argument(
        "--tier",
        choices=("quick", "long", "all"),
        default="all",
        help="quick runs on every commit; long takes minutes",
    )
    p.add_argument("--limit", type=int, default=0, help="Run at most N expanded cases (0 = all)")
    p.add_argument(
        "--jobs",
        type=int,
        default=max(1, min(os.cpu_count() or 1, 16)),
        help="Parallel worker count",
    )
    p.add_argument(
        "--binary",
        type=Path,
        default=DEFAULT_BINARY,
        help=f"Emulator binary (default: {DEFAULT_BINARY})",
    )
    p.add_argument(
        "--disc",
        type=Path,
        default=None,
        help="Disc image or extracted folder (auto-detected if omitted)",
    )
    p.add_argument(
        "--snapshot", type=Path, default=None, help="Start snapshot file for snapshot-based suites"
    )
    p.add_argument(
        "--out",
        type=Path,
        default=DEFAULT_OUT,
        help=f"Output root directory (default: {DEFAULT_OUT})",
    )
    p.add_argument("--timeout", type=int, default=300, help="Per-case wall timeout in seconds")
    p.add_argument(
        "--soak-seeds", default=None, help="Override soak seeds as START..END (e.g. 1..32)"
    )
    p.add_argument(
        "--soak-frames",
        type=int,
        default=11558,
        help="VBlanks per seed when --soak-seeds is used",
    )
    p.add_argument(
        "--collect",
        action="store_true",
        help="Run with ASan/UBSan halt_on_error=0, log to sanitizer.log, and deduplicate findings",
    )
    return p


def result_line(res: CaseResult) -> str:
    head = f"[{res.status}] {res.case_id} ({res.elapsed_sec:.2f}s)"
    return f"{head}\n    {res.error}" if res.error else head


def _parse_bundle_metadata(backtrace_path: Path) -> tuple[int, bool]:
    if not backtrace_path.is_file():
        return 0, False
    vsync = 0
    fast_cd = False
    for line in backtrace_path.read_text(encoding="utf-8", errors="replace").splitlines():
        if line.startswith("vsync:"):
            tail = line.split(":", 1)[1].strip()
            if tail.isdigit():
                vsync = int(tail)
        elif line.startswith("fast_cd_load:"):
            fast_cd = line.split(":", 1)[1].strip().lower() == "true"
    return vsync, fast_cd


def _resolve_bundle(target: Path) -> tuple[Path, Path | None, int, bool]:
    bundle_dir = target if target.is_dir() else target.parent
    input_file = target / "input.txt" if target.is_dir() else target
    if not input_file.is_file():
        raise FileNotFoundError(f"recording not found: {input_file}")
    snap = bundle_dir / "snapshot.bin"
    bt_vsync, fast_cd = _parse_bundle_metadata(bundle_dir / "backtrace.txt")
    return input_file, (snap if snap.is_file() else None), bt_vsync, fast_cd


def _run_bundle(
    at_text: str,
    *,
    binary: Path,
    disc: Path,
    work: Path,
    frames: int,
    snapshot: Path | None,
    game_args: list[str],
) -> tuple[subprocess.CompletedProcess[str], Path, str, str]:
    input_path = work / "input.txt"
    input_path.write_text(at_text, encoding="utf-8")
    report = work / "report.json"
    cmd = _build_base_cmd(
        binary,
        disc,
        work,
        extra_args=game_args,
        snapshot=snapshot,
        input_path=input_path,
        frames=frames,
        headless=True,
        mute_audio=True,
        report=report,
    )
    obs_dir = work / "obs"
    env = build_isolated_env(work, watch=False)
    replay = format_replay_cmd(cmd, work / "xdg", watch=False)
    proc = subprocess.run(cmd, check=False, capture_output=True, text=True, env=env)
    combined = (proc.stdout or "") + "\n" + (proc.stderr or "")
    game_log = obs_dir / "log.txt"
    if game_log.is_file():
        combined += "\n" + game_log.read_text(encoding="utf-8", errors="replace")
    (work / "run.log").write_text(combined, encoding="utf-8")
    return proc, report, combined, replay


def route_main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(prog="simulate.py route")
    parser.add_argument("action", choices=("explain", "replay"))
    parser.add_argument("file", type=Path, help="a crash bundle directory or recording input.txt")
    parser.add_argument("--binary", type=Path, default=DEFAULT_BINARY)
    parser.add_argument("--disc", type=Path, default=None)
    parser.add_argument("--report", type=Path, default=None, help="reuse a report.json of a replay")
    parser.add_argument("--out", type=Path, default=None, help="output directory for route replay")
    parser.add_argument(
        "--snapshot",
        action="store_true",
        help="start route replay from bundle snapshot.bin when present",
    )
    parser.add_argument("game_args", nargs="*", help="extra game flags such as --fast-cd-load")
    args = parser.parse_args(argv)
    try:
        input_file, snap_path, bt_vsync, fast_cd = _resolve_bundle(args.file)
    except FileNotFoundError as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 2
    at_text = routes.to_at_script(input_file.read_text(encoding="utf-8"))
    extra = list(args.game_args)
    if fast_cd and "--fast-cd-load" not in extra:
        extra.append("--fast-cd-load")
    report = args.report
    if report is None:
        if not args.binary.is_file():
            print(f"error: binary not found: {args.binary}", file=sys.stderr)
            return 2
        disc = args.disc or auto_detect_disc(args.binary)
        if disc is None:
            print("error: replaying needs --disc or BOF3_DISC (or pass --report)", file=sys.stderr)
            return 2
        last = max(
            [s + n for _, s, n in routes.parse_recording(at_text)]
            + ([bt_vsync] if bt_vsync > 0 else []),
            default=0,
        )
        work = (
            args.out.resolve()
            if args.out is not None
            else Path(tempfile.mkdtemp(prefix=f"bof3-{args.action}-"))
        )
        work.mkdir(parents=True, exist_ok=True)
        t0 = time.monotonic()
        proc, report, combined, replay_cmd = _run_bundle(
            at_text,
            binary=args.binary.resolve(),
            disc=disc.resolve(),
            work=work,
            frames=last + 60,
            snapshot=snap_path if (args.action == "replay" and args.snapshot) else None,
            game_args=extra,
        )
        elapsed = round(time.monotonic() - t0, 3)
    else:
        proc = None
        combined = ""
        replay_cmd = ""
        work = report.parent
        elapsed = 0.0

    rep_data = read_report(report)
    if args.action == "explain":
        images = rep_data.get("images", [])
        print(routes.explain(at_text, [(i["vblank"], i["image"]) for i in images]), end="")
        return 0

    crashes = sorted((work / "crashes").glob("crash-*")) if (work / "crashes").is_dir() else []
    errors: list[str] = []
    if proc is not None and proc.returncode != 0:
        errors.append(f"exit code {proc.returncode}")
    if any(marker in combined for marker in SANITIZER_MARKERS):
        errors.append("sanitizer report printed")
    if crashes:
        errors.append(f"crash bundle {crashes[0]}")
    if rep_data.get("status", 0) != 0:
        errors.append(f"report status {rep_data.get('status')}: {rep_data.get('reason', '')}")
    status = "PASS" if not errors else "FAIL"
    print(f"[{status}] {args.file} ({elapsed:.2f}s) vblanks={rep_data.get('vblanks', '?')}")
    for err in errors:
        print(f"    {err}")
    print(f"    log: {work / 'run.log'}")
    print(f"    replay: {replay_cmd}")
    return 0 if not errors else 1


def main(argv: list[str] | None = None) -> int:
    argv = sys.argv[1:] if argv is None else argv
    if argv[:1] == ["route"]:
        return route_main(argv[1:])
    args = build_parser().parse_args(argv)
    if args.soak_seeds:
        parts = args.soak_seeds.split("..")
        start_seed = int(parts[0])
        end_seed = int(parts[1]) if len(parts) > 1 else start_seed
        soak = next(c for c in expand_suite_toml(args.suite_file) if c.base_id == "soak-boot")
        selected = [
            dataclasses.replace(
                soak,
                case_id=f"soak-seed-{seed}",
                frames=args.soak_frames,
                input_cfg={"policy": "random", "seed": seed},
                params={"seed": seed},
            )
            for seed in range(start_seed, end_seed + 1)
        ]
    else:
        all_cases = expand_suite_toml(args.suite_file)
        suites = [s.strip() for s in args.suite.split(",") if s.strip()] if not args.case else None
        selected = filter_cases(all_cases, suites, args.case, args.limit, args.tier)

    if args.list:
        print_case_table(selected, args.out.resolve())
        return 0

    if not selected:
        print("error: no simulation cases matched", file=sys.stderr)
        return 2
    if args.watch and len(selected) != 1:
        print(
            f"error: --watch requires exactly 1 matched case, got {len(selected)}", file=sys.stderr
        )
        return 2
    if not args.binary.is_file():
        print(f"error: binary not found: {args.binary}", file=sys.stderr)
        return 2
    binary = args.binary.resolve()
    disc = args.disc or auto_detect_disc(binary)
    disc = disc.resolve() if disc is not None and disc.exists() else None
    out_root = args.out.resolve()
    snapshot_override = args.snapshot.resolve() if args.snapshot is not None else None

    out_root.mkdir(parents=True, exist_ok=True)
    checkpoints = prepare_all_checkpoints(
        selected,
        binary,
        disc,
        out_root,
        snapshot_override=snapshot_override,
        timeout_sec=args.timeout,
        collect=args.collect,
    )

    def _ckpt_for(c: SimCase) -> tuple[Path | None, str | None]:
        if not c.save_route:
            return None, None
        return checkpoints.get((c.save_route, c.save_frames), (None, None))

    def _run_serial(c: SimCase) -> CaseResult:
        ckpt_mcr, ckpt_err = _ckpt_for(c)
        res = run_case(
            c,
            binary,
            disc,
            out_root,
            watch=args.watch,
            snapshot_override=snapshot_override,
            timeout_sec=args.timeout,
            collect=args.collect,
            checkpoint_mcr=ckpt_mcr,
            checkpoint_error=ckpt_err,
        )
        print(result_line(res))
        return res

    results: list[CaseResult] = []
    if args.watch or args.jobs <= 1 or len(selected) == 1:
        results.extend(_run_serial(c) for c in selected)
    else:
        serial_cases = [c for c in selected if "max_wall_sec" in c.expect]
        parallel_cases = [c for c in selected if "max_wall_sec" not in c.expect]
        if parallel_cases:
            with concurrent.futures.ThreadPoolExecutor(max_workers=args.jobs) as pool:
                futs = {
                    pool.submit(
                        run_case,
                        c,
                        binary,
                        disc,
                        out_root,
                        watch=False,
                        snapshot_override=snapshot_override,
                        timeout_sec=args.timeout,
                        collect=args.collect,
                        checkpoint_mcr=_ckpt_for(c)[0],
                        checkpoint_error=_ckpt_for(c)[1],
                    ): c
                    for c in parallel_cases
                }
                for fut in concurrent.futures.as_completed(futs):
                    res = fut.result()
                    results.append(res)
                    print(result_line(res))
        results.extend(_run_serial(c) for c in serial_cases)
        order = {c.case_id: i for i, c in enumerate(selected)}
        results.sort(key=lambda r: order[r.case_id])

    passed = sum(1 for r in results if r.status == "PASS")
    failed = sum(1 for r in results if r.status == "FAIL")
    skipped = sum(1 for r in results if r.status == "SKIP")
    summary_path = out_root / "results.json"
    summary_path.write_text(
        json.dumps(
            {
                "passed": passed,
                "failed": failed,
                "skipped": skipped,
                "cases": [asdict(r) for r in results],
            },
            indent=2,
        )
        + "\n",
        encoding="utf-8",
    )
    print(f"\nSummary: {passed} passed, {failed} failed, {skipped} skipped -> {summary_path}")
    return 0 if failed == 0 else 1


if __name__ == "__main__":
    raise SystemExit(main())
