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
import fnmatch
import itertools
import json
import math
import os
import re
import shlex
import shutil
import struct
import subprocess
import sys
import time
import tomllib
import wave
import zlib
from dataclasses import asdict, dataclass, field
from pathlib import Path
from typing import Any

PNG_SIGNATURE = b"\x89PNG\r\n\x1a\n"
REPO_ROOT = Path(__file__).resolve().parent.parent
DEFAULT_SUITE = REPO_ROOT / "tests/sim/suite.toml"
DEFAULT_BINARY = Path("build/linux-x64/bof3")
DEFAULT_OUT = Path("build/simulate")
SAMPLE_GRID_SIDE = 128

MIN_MEAN_LUMA = 1.0
MIN_UNIQUE_RATIO = 0.001
MIN_SCENE_DIFF_RATIO = 0.005
MIN_SCENE_MEAN_DIFF = 0.1

SANITIZER_MARKERS = (
    "ERROR: AddressSanitizer",
    "ERROR: LeakSanitizer",
    "runtime error:",
    "SUMMARY: AddressSanitizer",
    "SUMMARY: UndefinedBehaviorSanitizer",
)


@dataclass(frozen=True)
class PngImage:
    width: int
    height: int
    bit_depth: int
    color_type: int
    channels: int
    pixels: bytes


@dataclass(frozen=True)
class ShotMetrics:
    at: str
    path: str
    exists: bool
    valid_png: bool
    width: int
    height: int
    mean_luma: float
    unique_sample_ratio: float
    not_black: bool
    error: str | None = None


@dataclass(frozen=True)
class SceneDiff:
    from_at: str
    to_at: str
    changed_ratio: float
    mean_abs_diff: float
    differ: bool
    error: str | None = None


@dataclass(frozen=True)
class AudioMetrics:
    path: str
    frames: int
    sample_rate: int
    channels: int
    peak: int
    rms: float
    passed: bool
    error: str | None = None


@dataclass(frozen=True)
class SimCase:
    case_id: str
    suite: str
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
    disc_env: str | None
    optional: bool
    snapshot: str | None
    save_mcr: str | None
    until_image: str | None
    non_vanilla: list[str]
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
                    suite=str(merged.get("suite", "default")),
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
                    disc_env=merged.get("disc_env"),
                    optional=bool(merged.get("optional", False)),
                    snapshot=merged.get("snapshot"),
                    save_mcr=merged.get("save_mcr"),
                    until_image=merged.get("until_image"),
                    non_vanilla=[str(flag) for flag in merged.get("non_vanilla", [])],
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


def _paeth_predictor(a: int, b: int, c: int) -> int:
    p = a + b - c
    pa = abs(p - a)
    pb = abs(p - b)
    pc = abs(p - c)
    if pa <= pb and pa <= pc:
        return a
    if pb <= pc:
        return b
    return c


def _unfilter_scanlines(raw: bytes, height: int, stride: int, bpp: int) -> bytes:
    expected_len = height * (1 + stride)
    if len(raw) != expected_len:
        raise ValueError(f"Decompressed PNG size mismatch: expected {expected_len}, got {len(raw)}")
    out = bytearray(height * stride)
    prev = bytearray(stride)
    raw_view = memoryview(raw)
    paeth = _paeth_predictor
    for row in range(height):
        src_off = row * (1 + stride)
        filt = raw[src_off]
        src = raw_view[src_off + 1 : src_off + 1 + stride]
        dst = bytearray(stride)
        if filt == 0:
            dst[:] = src
        elif filt == 1:
            for i in range(stride):
                dst[i] = (src[i] + (dst[i - bpp] if i >= bpp else 0)) & 0xFF
        elif filt == 2:
            for i in range(stride):
                dst[i] = (src[i] + prev[i]) & 0xFF
        elif filt == 3:
            for i in range(stride):
                left = dst[i - bpp] if i >= bpp else 0
                dst[i] = (src[i] + ((left + prev[i]) >> 1)) & 0xFF
        elif filt == 4:
            for i in range(stride):
                left = dst[i - bpp] if i >= bpp else 0
                up = prev[i]
                up_left = prev[i - bpp] if i >= bpp else 0
                dst[i] = (src[i] + paeth(left, up, up_left)) & 0xFF
        else:
            raise ValueError(f"Unsupported PNG filter type: {filt}")
        out_off = row * stride
        out[out_off : out_off + stride] = dst
        prev = dst
    return bytes(out)


def _decode_to_rgb(
    raw_pixels: bytes, width: int, height: int, color_type: int, channels: int, palette: bytes
) -> bytes:
    if color_type == 2:
        return raw_pixels
    rgb = bytearray(width * height * 3)
    if color_type == 6:
        for i in range(width * height):
            rgb[i * 3 : i * 3 + 3] = raw_pixels[i * 4 : i * 4 + 3]
    elif color_type in (0, 4):
        for i in range(width * height):
            g = raw_pixels[i * channels]
            rgb[i * 3 : i * 3 + 3] = bytes((g, g, g))
    elif color_type == 3:
        if len(palette) < 3:
            raise ValueError("Indexed PNG missing PLTE chunk")
        for i, idx in enumerate(raw_pixels):
            p_off = idx * 3
            rgb[i * 3 : i * 3 + 3] = palette[p_off : p_off + 3]
    return bytes(rgb)


def parse_png(path: Path) -> PngImage:
    data = path.read_bytes()
    if len(data) < 8 or data[:8] != PNG_SIGNATURE:
        raise ValueError("Invalid PNG signature")
    offset = 8
    ihdr_data: bytes | None = None
    palette = b""
    idat_chunks: list[bytes] = []
    seen_iend = False
    while offset + 12 <= len(data):
        length, chunk_type = struct.unpack(">I4s", data[offset : offset + 8])
        payload_start = offset + 8
        payload_end = payload_start + length
        crc_end = payload_end + 4
        if crc_end > len(data):
            raise ValueError(f"Truncated PNG chunk: {chunk_type!r}")
        payload = data[payload_start:payload_end]
        (expected_crc,) = struct.unpack(">I", data[payload_end:crc_end])
        if (zlib.crc32(chunk_type + payload) & 0xFFFFFFFF) != expected_crc:
            raise ValueError(f"CRC mismatch in PNG chunk {chunk_type!r}")
        if chunk_type == b"IHDR":
            ihdr_data = payload
        elif chunk_type == b"PLTE":
            palette = payload
        elif chunk_type == b"IDAT":
            idat_chunks.append(payload)
        elif chunk_type == b"IEND":
            seen_iend = True
            break
        offset = crc_end
    if ihdr_data is None or len(ihdr_data) != 13 or not seen_iend or not idat_chunks:
        raise ValueError("Malformed PNG chunks")
    width, height, bit_depth, color_type, compression, filter_method, interlace = struct.unpack(
        ">IIBBBBB", ihdr_data
    )
    if (
        width == 0
        or height == 0
        or bit_depth != 8
        or compression != 0
        or filter_method != 0
        or interlace != 0
    ):
        raise ValueError("Unsupported PNG format")
    channels_map = {0: 1, 2: 3, 3: 1, 4: 2, 6: 4}
    if color_type not in channels_map:
        raise ValueError(f"Unsupported PNG color type: {color_type}")
    channels = channels_map[color_type]
    decompressed = zlib.decompress(b"".join(idat_chunks))
    unfiltered = _unfilter_scanlines(decompressed, height, width * channels, channels)
    rgb = _decode_to_rgb(unfiltered, width, height, color_type, channels, palette)
    return PngImage(width, height, bit_depth, color_type, 3, rgb)


def analyze_shot(at: str, path: Path) -> tuple[ShotMetrics, list[tuple[int, int, int]] | None]:
    if not path.is_file():
        return ShotMetrics(at, str(path), False, False, 0, 0, 0.0, 0.0, False, "file missing"), None
    try:
        img = parse_png(path)
    except (OSError, ValueError, zlib.error, struct.error) as exc:
        return ShotMetrics(at, str(path), True, False, 0, 0, 0.0, 0.0, False, str(exc)), None
    cols = min(img.width, SAMPLE_GRID_SIDE)
    rows = min(img.height, SAMPLE_GRID_SIDE)
    pixels = img.pixels
    samples = [
        (
            pixels[((gy * img.height // rows) * img.width + (gx * img.width // cols)) * 3],
            pixels[((gy * img.height // rows) * img.width + (gx * img.width // cols)) * 3 + 1],
            pixels[((gy * img.height // rows) * img.width + (gx * img.width // cols)) * 3 + 2],
        )
        for gy in range(rows)
        for gx in range(cols)
    ]
    mean_luma = sum(0.2126 * r + 0.7152 * g + 0.0722 * b for r, g, b in samples) / len(samples)
    unique_ratio = len(set(samples)) / len(samples)
    not_black = mean_luma >= MIN_MEAN_LUMA and unique_ratio >= MIN_UNIQUE_RATIO
    err = None if not_black else "frame appears solid black or uniform"
    return (
        ShotMetrics(
            at,
            str(path),
            True,
            True,
            img.width,
            img.height,
            round(mean_luma, 3),
            round(unique_ratio, 6),
            not_black,
            err,
        ),
        samples,
    )


def compare_adjacent_shots(
    frames: list[str], samples_by_frame: dict[str, list[tuple[int, int, int]] | None]
) -> list[SceneDiff]:
    diffs: list[SceneDiff] = []
    for prev_f, next_f in zip(frames, frames[1:], strict=False):
        a = samples_by_frame.get(prev_f)
        b = samples_by_frame.get(next_f)
        if a is None or b is None:
            diffs.append(SceneDiff(prev_f, next_f, 0.0, 0.0, False, "missing or invalid shot"))
            continue
        if len(a) != len(b):
            diffs.append(SceneDiff(prev_f, next_f, 1.0, 255.0, True))
            continue
        changed = 0
        total_diff = 0
        for (r1, g1, b1), (r2, g2, b2) in zip(a, b, strict=True):
            dr, dg, db = abs(r1 - r2), abs(g1 - g2), abs(b1 - b2)
            total_diff += dr + dg + db
            if dr > 2 or dg > 2 or db > 2:
                changed += 1
        ratio = changed / len(a)
        mean_diff = total_diff / (len(a) * 3)
        differ = ratio >= MIN_SCENE_DIFF_RATIO and mean_diff >= MIN_SCENE_MEAN_DIFF
        diffs.append(
            SceneDiff(
                prev_f,
                next_f,
                round(ratio, 6),
                round(mean_diff, 3),
                differ,
                None if differ else "adjacent shots are identical or nearly frozen",
            )
        )
    return diffs


def analyze_audio(path: Path, expect_audio: dict[str, Any]) -> AudioMetrics:
    if not path.is_file():
        return AudioMetrics(str(path), 0, 0, 0, 0, 0.0, False, "audio file missing")
    try:
        with wave.open(str(path), "rb") as w:
            frames = w.getnframes()
            channels = w.getnchannels()
            sample_rate = w.getframerate()
            raw = w.readframes(frames)
    except (OSError, wave.Error) as exc:
        return AudioMetrics(str(path), 0, 0, 0, 0, 0.0, False, str(exc))
    if frames == 0:
        return AudioMetrics(str(path), 0, sample_rate, channels, 0, 0.0, False, "audio file empty")
    samples = struct.unpack(f"<{frames * channels}h", raw)
    peak = max(abs(s) for s in samples)
    rms = math.sqrt(sum(s * s for s in samples) / len(samples))
    min_peak = int(expect_audio.get("min_peak", 1))
    min_rms = float(expect_audio.get("min_rms", 0.0))
    ok = peak >= min_peak and rms >= min_rms
    err = (
        None if ok else f"audio below threshold (peak={peak}<{min_peak} or rms={rms:.1f}<{min_rms})"
    )
    return AudioMetrics(str(path), frames, sample_rate, channels, peak, round(rms, 2), ok, err)


def write_sim_setup_toml(path: Path, setup: dict[str, Any]) -> None:
    lines: list[str] = []
    for key, val in setup.items():
        if isinstance(val, bool):
            lines.append(f"{key} = {'true' if val else 'false'}")
        elif isinstance(val, int):
            lines.append(f"{key} = {val}")
        elif isinstance(val, str):
            lines.append(f'{key} = "{val}"')
        elif isinstance(val, list):
            items = ", ".join(str(int(v)) for v in val)
            lines.append(f"{key} = [{items}]")
    path.write_text("\n".join(lines) + "\n", encoding="utf-8")


def build_isolated_env(case_dir: Path, watch: bool, mcr_path: Path | None = None) -> dict[str, str]:
    env = os.environ.copy()
    xdg = case_dir / "xdg"
    xdg.mkdir(parents=True, exist_ok=True)
    env["XDG_DATA_HOME"] = str(xdg)
    env["XDG_CONFIG_HOME"] = str(xdg)
    env.setdefault("ASAN_OPTIONS", "detect_leaks=0")
    env.setdefault("UBSAN_OPTIONS", "print_stacktrace=1:halt_on_error=1")
    if not watch:
        env["SDL_VIDEO_DRIVER"] = "offscreen"
        env.pop("SDL_AUDIO_DRIVER", None)
    if mcr_path is not None:
        save_dir = case_dir / "saves"
        save_dir.mkdir(parents=True, exist_ok=True)
        shutil.copy2(mcr_path, save_dir / "card1.mcr")
        env["BOF3_SAVE_DIR"] = str(save_dir)
    return env


def format_replay_cmd(cmd: list[str], xdg_dir: Path, watch: bool) -> str:
    prefix = [
        f"XDG_DATA_HOME={shlex.quote(str(xdg_dir))}",
        f"XDG_CONFIG_HOME={shlex.quote(str(xdg_dir))}",
    ]
    if not watch:
        prefix.append("SDL_VIDEO_DRIVER=offscreen")
    return " ".join(prefix + [shlex.quote(c) for c in cmd])


def _append_mode_args(cmd: list[str], case: SimCase, *, watch: bool) -> None:
    cmd.append("--vanilla")
    cmd.extend(case.non_vanilla)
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
    policy = case.input_cfg.get("policy", "none")
    if policy == "route":
        route = Path(case.input_cfg["route"])
        if not route.is_absolute():
            route = REPO_ROOT / route
        cmd.extend(["--input", str(route)])
    elif policy == "script":
        script_path = case_dir / "input_script.txt"
        steps = case.input_cfg.get("steps", [])
        script_path.write_text("\n".join(steps) + "\n", encoding="utf-8")
        cmd.extend(["--input", str(script_path)])
    elif policy == "random":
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
    cmd: list[str] = [str(binary), "--disc", str(disc)]
    _append_mode_args(cmd, case, watch=watch)

    snap_path = snapshot_override if case.start == "snapshot" and snapshot_override else None
    if snap_path is None and case.snapshot:
        snap_path = Path(case.snapshot)
    if snap_path is not None:
        cmd.extend(["--load-snapshot", str(snap_path)])

    if case.setup:
        setup_path = case_dir / "sim_setup.toml"
        write_sim_setup_toml(setup_path, case.setup)
        cmd.extend(["--sim-setup", str(setup_path)])

    _append_input_args(cmd, case, case_dir)

    out_dir = case_dir / "obs"
    out_dir.mkdir(parents=True, exist_ok=True)
    cmd.extend(["--out", str(out_dir), "--crash-dir", str(case_dir / "crashes")])
    shots = case.expect.get("shots")
    if shots:
        cmd.extend(["--shot", ",".join(str(f) for f in shots)])
    audio_path: Path | None = None
    if case.expect.get("audio") and not watch:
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


def _wav_rms(path: Path) -> float:
    with wave.open(str(path), "rb") as w:
        data = w.readframes(w.getnframes())
    count = len(data) // 2
    if count == 0:
        return 0.0
    samples = struct.unpack(f"<{count}h", data[: count * 2])
    return math.sqrt(sum(v * v for v in samples) / count)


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
            *case.non_vanilla,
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


def _run_golden_log_case(case: SimCase, binary: Path, disc: Path, case_dir: Path) -> CaseResult:
    log_path = case_dir / "quiet.log"
    out_dir = case_dir / "obs"
    cmd = [
        str(binary),
        "--vanilla",
        *case.non_vanilla,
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
        s = re.sub(r"disc image .*\.cue", "disc image PATH", s)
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


def _ensure_reference_ppm(disc: Path, at: str, ref_dir: Path) -> Path | None:
    if shutil.which("cargo") is None:
        return None
    pattern = str(ref_dir / "title_{}.ppm")
    ref_ppm = dump_file(pattern, at)
    if ref_ppm.is_file():
        return ref_ppm
    ref_dir.mkdir(parents=True, exist_ok=True)
    subprocess.run(
        [
            "cargo",
            "build",
            "-q",
            "--release",
            "--manifest-path",
            str(REPO_ROOT / "tools/reference/Cargo.toml"),
            "--target-dir",
            str(ref_dir),
        ],
        check=True,
    )
    subprocess.run([str(ref_dir / "release/bof3-reference"), str(disc), at, pattern], check=True)
    return ref_ppm


def _run_vram_reference_case(case: SimCase, binary: Path, disc: Path, case_dir: Path) -> CaseResult:
    if case.disc_env:
        env_disc = os.environ.get(case.disc_env, "").strip()
        if not env_disc:
            return CaseResult(
                case.case_id,
                case.suite,
                "SKIP",
                0,
                0.0,
                str(case_dir),
                "",
                error=f"{case.disc_env} unset",
            )
        disc = Path(env_disc)
    at = str(case.expect.get("reference_at", case.frames))
    pattern = str(case_dir / "vram_{}.ppm")
    ppm = dump_file(pattern, at)
    cmd = [
        str(binary),
        "--disc",
        str(disc),
        "--vanilla",
        *case.non_vanilla,
        "--mute-audio",
        "--frames",
        str(case.frames),
        "--dump-vram",
        at,
        pattern,
    ]
    env = build_isolated_env(case_dir, watch=False)
    t0 = time.monotonic()
    proc = subprocess.run(cmd, env=env, capture_output=True, text=True, check=False, timeout=180)
    elapsed = round(time.monotonic() - t0, 3)
    replay = format_replay_cmd(cmd, case_dir / "xdg", watch=False)
    combined = (proc.stdout or "") + "\n" + (proc.stderr or "")
    if proc.returncode != 0 or not ppm.is_file():
        return CaseResult(
            case.case_id,
            case.suite,
            "FAIL",
            proc.returncode,
            elapsed,
            str(case_dir),
            replay,
            error=f"exit {proc.returncode} or missing VRAM dump",
        )
    if "the game called" in combined or "memory fault" in combined:
        return CaseResult(
            case.case_id,
            case.suite,
            "FAIL",
            proc.returncode,
            elapsed,
            str(case_dir),
            replay,
            error="unserved call or memory fault",
        )
    ref_ppm = _ensure_reference_ppm(disc, at, REPO_ROOT / "build/reference")
    if ref_ppm is not None:
        for rect, minimum in (
            ("320,0,704,512", "1.0"),
            ("0,0,320,240", "0.98"),
            ("0,240,320,240", "0.98"),
        ):
            cmp_proc = subprocess.run(
                [
                    sys.executable,
                    str(REPO_ROOT / "tools/gen.py"),
                    "compare",
                    str(ppm),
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
            if cmp_proc.returncode != 0:
                return CaseResult(
                    case.case_id,
                    case.suite,
                    "FAIL",
                    cmp_proc.returncode,
                    elapsed,
                    str(case_dir),
                    replay,
                    error=f"VRAM diff failed on rect {rect}",
                )
    return CaseResult(case.case_id, case.suite, "PASS", 0, elapsed, str(case_dir), replay)


def run_case(
    case: SimCase,
    binary: Path,
    disc: Path,
    out_root: Path,
    *,
    watch: bool = False,
    snapshot_override: Path | None = None,
    timeout_sec: int = 300,
) -> CaseResult:
    case_dir = out_root / case.case_id
    case_dir.mkdir(parents=True, exist_ok=True)
    if case.kind == "no_disc":
        res = _run_no_disc_case(case, binary, case_dir)
    elif case.kind == "golden_log":
        res = _run_golden_log_case(case, binary, disc, case_dir)
    elif case.kind == "turbo_equivalence":
        res = _run_turbo_equivalence_case(case, binary, disc, case_dir)
    elif case.kind == "vram_reference":
        res = _run_vram_reference_case(case, binary, disc, case_dir)
    else:
        res = _run_standard_case(
            case,
            binary,
            disc,
            case_dir,
            watch=watch,
            snapshot_override=snapshot_override,
            timeout_sec=timeout_sec,
        )
    (case_dir / "result.json").write_text(
        json.dumps(asdict(res), indent=2) + "\n", encoding="utf-8"
    )
    return res


def shot_paths_from_report(report: Path) -> dict[str, Path]:
    try:
        shots = json.loads(report.read_text(encoding="utf-8"))["artifacts"]["shots"]
    except (OSError, ValueError, KeyError):
        return {}
    return {str(s["at"]): Path(s["path"]) for s in shots}


def _run_standard_case(
    case: SimCase,
    binary: Path,
    disc: Path,
    case_dir: Path,
    *,
    watch: bool,
    snapshot_override: Path | None,
    timeout_sec: int,
) -> CaseResult:
    if case.start == "snapshot" and snapshot_override is None and not case.snapshot:
        return CaseResult(
            case.case_id,
            case.suite,
            "SKIP",
            0,
            0.0,
            str(case_dir),
            "",
            error="requires --snapshot <path> (no snapshot configured)",
        )
    mcr_path = Path(case.save_mcr) if case.save_mcr else None
    cmd, audio_path = build_case_command(
        case, binary, disc, case_dir, watch=watch, snapshot_override=snapshot_override
    )
    env = build_isolated_env(case_dir, watch=watch, mcr_path=mcr_path)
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
    combined = stdout_text + "\n" + stderr_text
    (case_dir / "run.log").write_text(combined, encoding="utf-8")
    sanitizer_hit = any(marker in combined for marker in SANITIZER_MARKERS)
    crashes_dir = case_dir / "crashes"
    bundles = sorted(crashes_dir.glob("crash-*")) if crashes_dir.is_dir() else []
    crash_bundle = str(bundles[0]) if bundles else None

    shots: list[ShotMetrics] = []
    samples_by_frame: dict[str, list[tuple[int, int, int]] | None] = {}
    shot_frames = [str(f) for f in case.expect.get("shots", [])]
    shot_paths = shot_paths_from_report(case_dir / "obs" / "report.json")
    for at in shot_frames:
        metrics, samples = analyze_shot(at, shot_paths.get(at, case_dir / "obs" / f"shot-{at}"))
        shots.append(metrics)
        samples_by_frame[at] = samples
    diffs = (
        compare_adjacent_shots(shot_frames, samples_by_frame)
        if case.expect.get("shots_progress")
        else []
    )
    audio_metrics = (
        analyze_audio(audio_path, case.expect["audio"])
        if (audio_path and case.expect.get("audio"))
        else None
    )

    errors: list[str] = []
    if timed_out:
        errors.append(f"timed out after {timeout_sec}s")
    if rc != 0:
        errors.append(f"exit code {rc}")
    if sanitizer_hit:
        errors.append("sanitizer report detected")
    if crash_bundle:
        errors.append(f"crash bundle {Path(crash_bundle).name}")
    if case.expect.get("shots_not_black") and not all(s.valid_png and s.not_black for s in shots):
        errors.append("one or more shots black or missing")
    if case.expect.get("shots_progress") and not all(d.differ for d in diffs):
        errors.append("adjacent shots did not progress")
    if audio_metrics is not None and not audio_metrics.passed:
        errors.append(audio_metrics.error or "audio check failed")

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
        error="; ".join(errors) if errors else None,
    )


def filter_cases(
    cases: list[SimCase], suites: list[str] | None, case_patterns: list[str] | None, limit: int
) -> list[SimCase]:
    selected = cases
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
        help="Comma-separated suite tags (frontier,slice,video,soak,extreme,all)",
    )
    p.add_argument(
        "--case", action="append", default=None, help="Specific case ID or glob (repeatable)"
    )
    p.add_argument(
        "--watch",
        action="store_true",
        help="Run one selected case visibly with rendering and live audio on",
    )
    p.add_argument("--list", action="store_true", help="List expanded case IDs and exit")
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
    return p


def main(argv: list[str] | None = None) -> int:
    args = build_parser().parse_args(argv)
    if args.soak_seeds:
        parts = args.soak_seeds.split("..")
        start_seed = int(parts[0])
        end_seed = int(parts[1]) if len(parts) > 1 else start_seed
        selected = [
            SimCase(
                case_id=f"soak-seed-{s}",
                suite="soak",
                kind="run",
                start="boot",
                frames=args.soak_frames,
                hang_timeout=20,
                internal_res=1,
                hud_mode=-1,
                headless=True,
                offscreen=False,
                unthrottled=False,
                mute_audio=True,
                disc_env=None,
                optional=False,
                snapshot=None,
                save_mcr=None,
                until_image=None,
                non_vanilla=[],
                input_cfg={"policy": "random", "seed": s},
                setup={},
                expect={"no_fault": True, "no_sanitizer": True, "no_hang": True},
                params={"seed": s},
            )
            for s in range(start_seed, end_seed + 1)
        ]
    else:
        all_cases = expand_suite_toml(args.suite_file)
        suites = [s.strip() for s in args.suite.split(",") if s.strip()] if not args.case else None
        selected = filter_cases(all_cases, suites, args.case, args.limit)

    if args.list:
        for c in selected:
            print(f"{c.suite:10s} {c.case_id}")
        print(f"Total: {len(selected)} case(s)")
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
    if disc is None or not disc.exists():
        print("error: --disc is required (or set BOF3_DISC)", file=sys.stderr)
        return 2
    disc = disc.resolve()
    out_root = args.out.resolve()
    snapshot_override = args.snapshot.resolve() if args.snapshot is not None else None

    out_root.mkdir(parents=True, exist_ok=True)
    results: list[CaseResult] = []
    if args.watch or args.jobs <= 1 or len(selected) == 1:
        for c in selected:
            res = run_case(
                c,
                binary,
                disc,
                out_root,
                watch=args.watch,
                snapshot_override=snapshot_override,
                timeout_sec=args.timeout,
            )
            results.append(res)
            print(
                f"[{res.status}] {res.case_id} ({res.elapsed_sec:.2f}s) {res.error or ''}".rstrip()
            )
    else:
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
                ): c
                for c in selected
            }
            for fut in concurrent.futures.as_completed(futs):
                res = fut.result()
                results.append(res)
                print(
                    f"[{res.status}] {res.case_id} ({res.elapsed_sec:.2f}s) {res.error or ''}".rstrip()
                )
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
