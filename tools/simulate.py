#!/usr/bin/env python3
"""Automate deterministic silent offscreen Vulkan simulation runs and verify PNG shots."""

from __future__ import annotations

import argparse
import json
import os
import struct
import subprocess
import sys
import time
import zlib
from dataclasses import asdict, dataclass
from pathlib import Path

PNG_SIGNATURE = b"\x89PNG\r\n\x1a\n"
DEFAULT_BINARY = Path("build/linux-x64/src/game/bof3")
DEFAULT_OUT = Path("build/simulate")
DEFAULT_FRAMES = 1500
DEFAULT_SHOTS = "650,1040,1480"
SAMPLE_GRID_SIDE = 128

MIN_MEAN_LUMA = 1.0
MIN_UNIQUE_RATIO = 0.001
MIN_SCENE_DIFF_RATIO = 0.005
MIN_SCENE_MEAN_DIFF = 0.1

MATRIX_CONFIGS: tuple[tuple[str, int, int], ...] = (
    ("1x-hud1", 1, 1),
    ("2x-hud3", 2, 3),
    ("4x-hud4", 4, 4),
)

# Game-specific preset: Title -> Start -> New Game -> Name Entry -> Dauna Mine.
DEFAULT_ROUTE_PRESET = (
    "# clock: frames\n0008@600-615 0008@750-765 4000@1000-1015 0008@1080-1095 4000@1220-1235\n"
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
    frame: int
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
    from_frame: int
    to_frame: int
    changed_ratio: float
    mean_abs_diff: float
    differ: bool
    error: str | None = None


@dataclass(frozen=True)
class RunSummary:
    label: str
    out_dir: str
    internal_res: int
    hud_mode: int
    frames: int
    elapsed_sec: float
    exit_code: int
    shots: list[ShotMetrics]
    scene_diffs: list[SceneDiff]
    passed: bool
    error: str | None = None


def parse_shots_csv(raw: str) -> list[int]:
    frames: list[int] = []
    for part in raw.split(","):
        token = part.strip()
        if not token:
            continue
        frame = int(token)
        if frame <= 0:
            raise ValueError(f"Shot frame must be positive, got {frame}")
        frames.append(frame)
    if not frames:
        raise ValueError("At least one shot frame must be provided")
    return frames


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
                left = dst[i - bpp] if i >= bpp else 0
                dst[i] = (src[i] + left) & 0xFF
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


def _channels_for_color_type(color_type: int) -> int:
    mapping = {0: 1, 2: 3, 3: 1, 4: 2, 6: 4}
    if color_type not in mapping:
        raise ValueError(f"Unsupported PNG color type: {color_type}")
    return mapping[color_type]


def _decode_to_rgb(
    raw_pixels: bytes,
    width: int,
    height: int,
    color_type: int,
    channels: int,
    palette: bytes,
) -> bytes:
    if color_type == 2:
        return raw_pixels

    rgb = bytearray(width * height * 3)
    if color_type == 6:
        for i in range(width * height):
            src = i * 4
            dst = i * 3
            rgb[dst : dst + 3] = raw_pixels[src : src + 3]
    elif color_type in (0, 4):
        for i in range(width * height):
            g = raw_pixels[i * channels]
            dst = i * 3
            rgb[dst] = g
            rgb[dst + 1] = g
            rgb[dst + 2] = g
    elif color_type == 3:
        if len(palette) < 3:
            raise ValueError("Indexed PNG missing PLTE chunk")
        for i, idx in enumerate(raw_pixels):
            p_off = idx * 3
            if p_off + 3 > len(palette):
                raise ValueError(f"Palette index out of range: {idx}")
            dst = i * 3
            rgb[dst : dst + 3] = palette[p_off : p_off + 3]
    return bytes(rgb)


def _read_png_chunks(data: bytes) -> tuple[bytes, bytes, list[bytes]]:
    if len(data) < len(PNG_SIGNATURE) or data[:8] != PNG_SIGNATURE:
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
        actual_crc = zlib.crc32(chunk_type + payload) & 0xFFFFFFFF
        if actual_crc != expected_crc:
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

    if ihdr_data is None or len(ihdr_data) != 13:
        raise ValueError("Missing or invalid IHDR chunk")
    if not seen_iend:
        raise ValueError("Missing IEND chunk")
    if not idat_chunks:
        raise ValueError("Missing IDAT chunk")

    return ihdr_data, palette, idat_chunks


def parse_png(path: Path) -> PngImage:
    ihdr_data, palette, idat_chunks = _read_png_chunks(path.read_bytes())

    width, height, bit_depth, color_type, compression, filter_method, interlace = struct.unpack(
        ">IIBBBBB", ihdr_data
    )
    if width == 0 or height == 0:
        raise ValueError(f"Invalid PNG dimensions: {width}x{height}")
    if bit_depth != 8:
        raise ValueError(f"Unsupported PNG bit depth: {bit_depth}")
    if compression != 0 or filter_method != 0:
        raise ValueError(
            f"Unsupported PNG compression/filter method: {compression}/{filter_method}"
        )
    if interlace != 0:
        raise ValueError(f"Interlaced PNG is not supported: {interlace}")

    channels = _channels_for_color_type(color_type)
    decompressed = zlib.decompress(b"".join(idat_chunks))
    unfiltered = _unfilter_scanlines(decompressed, height, width * channels, channels)
    rgb = _decode_to_rgb(unfiltered, width, height, color_type, channels, palette)
    return PngImage(
        width=width,
        height=height,
        bit_depth=bit_depth,
        color_type=color_type,
        channels=3,
        pixels=rgb,
    )


def sample_rgb_grid(img: PngImage, grid_side: int = SAMPLE_GRID_SIDE) -> list[tuple[int, int, int]]:
    cols = min(img.width, grid_side)
    rows = min(img.height, grid_side)
    pixels = img.pixels
    width = img.width
    height = img.height
    samples: list[tuple[int, int, int]] = []

    for gy in range(rows):
        y = (gy * height) // rows
        row_off = y * width
        for gx in range(cols):
            x = (gx * width) // cols
            idx = (row_off + x) * 3
            samples.append((pixels[idx], pixels[idx + 1], pixels[idx + 2]))
    return samples


def analyze_shot(frame: int, path: Path) -> tuple[ShotMetrics, list[tuple[int, int, int]] | None]:
    if not path.is_file():
        return (
            ShotMetrics(
                frame=frame,
                path=str(path),
                exists=False,
                valid_png=False,
                width=0,
                height=0,
                mean_luma=0.0,
                unique_sample_ratio=0.0,
                not_black=False,
                error="file missing",
            ),
            None,
        )

    try:
        img = parse_png(path)
    except (OSError, ValueError, zlib.error, struct.error) as exc:
        return (
            ShotMetrics(
                frame=frame,
                path=str(path),
                exists=True,
                valid_png=False,
                width=0,
                height=0,
                mean_luma=0.0,
                unique_sample_ratio=0.0,
                not_black=False,
                error=str(exc),
            ),
            None,
        )

    samples = sample_rgb_grid(img)
    total_luma = sum(0.2126 * r + 0.7152 * g + 0.0722 * b for r, g, b in samples)
    mean_luma = total_luma / len(samples)
    unique_ratio = len(set(samples)) / len(samples)
    not_black = mean_luma >= MIN_MEAN_LUMA and unique_ratio >= MIN_UNIQUE_RATIO
    error = None if not_black else "frame appears solid black or uniform"

    return (
        ShotMetrics(
            frame=frame,
            path=str(path),
            exists=True,
            valid_png=True,
            width=img.width,
            height=img.height,
            mean_luma=round(mean_luma, 3),
            unique_sample_ratio=round(unique_ratio, 6),
            not_black=not_black,
            error=error,
        ),
        samples,
    )


def compare_adjacent_shots(
    frames: list[int],
    samples_by_frame: dict[int, list[tuple[int, int, int]] | None],
) -> list[SceneDiff]:
    diffs: list[SceneDiff] = []
    for prev_frame, next_frame in zip(frames, frames[1:], strict=False):
        prev_samples = samples_by_frame.get(prev_frame)
        next_samples = samples_by_frame.get(next_frame)
        if prev_samples is None or next_samples is None:
            diffs.append(
                SceneDiff(
                    from_frame=prev_frame,
                    to_frame=next_frame,
                    changed_ratio=0.0,
                    mean_abs_diff=0.0,
                    differ=False,
                    error="missing or invalid shot",
                )
            )
            continue

        if len(prev_samples) != len(next_samples):
            diffs.append(
                SceneDiff(
                    from_frame=prev_frame,
                    to_frame=next_frame,
                    changed_ratio=1.0,
                    mean_abs_diff=255.0,
                    differ=True,
                )
            )
            continue

        changed = 0
        total_diff = 0
        for (r1, g1, b1), (r2, g2, b2) in zip(prev_samples, next_samples, strict=True):
            dr = abs(r1 - r2)
            dg = abs(g1 - g2)
            db = abs(b1 - b2)
            total_diff += dr + dg + db
            if dr > 2 or dg > 2 or db > 2:
                changed += 1

        count = len(prev_samples)
        changed_ratio = changed / count
        mean_abs_diff = total_diff / (count * 3)
        differ = changed_ratio >= MIN_SCENE_DIFF_RATIO and mean_abs_diff >= MIN_SCENE_MEAN_DIFF
        error = None if differ else "adjacent shots are identical or nearly frozen"
        diffs.append(
            SceneDiff(
                from_frame=prev_frame,
                to_frame=next_frame,
                changed_ratio=round(changed_ratio, 6),
                mean_abs_diff=round(mean_abs_diff, 3),
                differ=differ,
                error=error,
            )
        )
    return diffs


def prepare_route_file(input_path: Path | None, out_dir: Path) -> Path:
    if input_path is not None:
        if not input_path.is_file():
            raise FileNotFoundError(f"Input route file not found: {input_path}")
        return input_path

    route_path = out_dir / "route.txt"
    route_path.write_text(DEFAULT_ROUTE_PRESET, encoding="utf-8")
    return route_path


def run_simulation(
    label: str,
    binary_path: Path,
    disc_path: Path,
    out_dir: Path,
    internal_res: int,
    hud_mode: int,
    frames: int,
    shot_frames: list[int],
    input_file: Path | None,
) -> RunSummary:
    out_dir.mkdir(parents=True, exist_ok=True)
    route_path = prepare_route_file(input_file, out_dir)

    for frame in shot_frames:
        stale_shot = out_dir / f"shot-{frame}.png"
        if stale_shot.exists():
            stale_shot.unlink()

    shots_csv = ",".join(str(frame) for frame in shot_frames)
    cmd = [
        str(binary_path),
        "--offscreen",
        "--no-audio-output",
        "--unthrottled",
        "--disc",
        str(disc_path),
        "--input",
        str(route_path),
        "--frames",
        str(frames),
        "--shot",
        shots_csv,
        "--out",
        str(out_dir),
        "--internal-res",
        str(internal_res),
    ]
    if hud_mode >= 0:
        cmd.extend(["--hud-mode", str(hud_mode)])

    env = os.environ.copy()
    env["SDL_VIDEO_DRIVER"] = "offscreen"
    env["SDL_AUDIO_DRIVER"] = "dummy"

    start = time.monotonic()
    proc = subprocess.run(cmd, env=env, capture_output=True, text=True, check=False)
    elapsed = round(time.monotonic() - start, 3)

    shots: list[ShotMetrics] = []
    samples_by_frame: dict[int, list[tuple[int, int, int]] | None] = {}
    for frame in shot_frames:
        metrics, samples = analyze_shot(frame, out_dir / f"shot-{frame}.png")
        shots.append(metrics)
        samples_by_frame[frame] = samples

    scene_diffs = compare_adjacent_shots(shot_frames, samples_by_frame)
    shots_ok = all(s.valid_png and s.not_black for s in shots)
    diffs_ok = all(d.differ for d in scene_diffs)
    passed = proc.returncode == 0 and shots_ok and diffs_ok

    error: str | None = None
    if proc.returncode != 0:
        tail = (proc.stderr or proc.stdout or "").strip().splitlines()[-3:]
        detail = " | ".join(tail)
        error = f"process exited with code {proc.returncode}" + (f": {detail}" if detail else "")
    elif not shots_ok:
        error = "one or more shots failed validation"
    elif not diffs_ok:
        error = "adjacent scene shots failed progression check"

    summary = RunSummary(
        label=label,
        out_dir=str(out_dir),
        internal_res=internal_res,
        hud_mode=hud_mode,
        frames=frames,
        elapsed_sec=elapsed,
        exit_code=proc.returncode,
        shots=shots,
        scene_diffs=scene_diffs,
        passed=passed,
        error=error,
    )
    (out_dir / "summary.json").write_text(
        json.dumps(asdict(summary), indent=2) + "\n", encoding="utf-8"
    )
    return summary


def print_run_table(summary: RunSummary) -> None:
    status = "PASS" if summary.passed else "FAIL"
    print(
        f"\n[{status}] {summary.label} "
        f"(res={summary.internal_res}x, hud={summary.hud_mode}, "
        f"exit={summary.exit_code}, time={summary.elapsed_sec:.2f}s)"
    )
    print("  Frame   Dimensions   Luma     UniqueRatio  ShotStatus")
    for shot in summary.shots:
        dims = f"{shot.width}x{shot.height}" if shot.valid_png else "-"
        shot_status = "OK" if (shot.valid_png and shot.not_black) else (shot.error or "FAIL")
        print(
            f"  {shot.frame:<6d}  {dims:<11s}  {shot.mean_luma:<7.2f}  "
            f"{shot.unique_sample_ratio:<11.4f}  {shot_status}"
        )
    if summary.scene_diffs:
        print("  Scene progression:")
        for diff in summary.scene_diffs:
            diff_status = "OK" if diff.differ else (diff.error or "FAIL")
            print(
                f"    {diff.from_frame} -> {diff.to_frame}: "
                f"changed={diff.changed_ratio * 100:.2f}%, "
                f"mean_diff={diff.mean_abs_diff:.2f} [{diff_status}]"
            )
    if summary.error:
        print(f"  Error: {summary.error}")


def print_matrix_table(summaries: list[RunSummary]) -> None:
    print("\nMatrix Summary:")
    print("  Config    Res  Hud  Exit  Time(s)  Shots  Diffs  Result")
    for run in summaries:
        shots_ok = all(s.valid_png and s.not_black for s in run.shots)
        diffs_ok = all(d.differ for d in run.scene_diffs)
        result = "PASS" if run.passed else "FAIL"
        print(
            f"  {run.label:<8s}  {run.internal_res}x   {run.hud_mode:<3d}  "
            f"{run.exit_code:<4d}  {run.elapsed_sec:<7.2f}  "
            f"{'OK' if shots_ok else 'FAIL':<5s}  {'OK' if diffs_ok else 'FAIL':<5s}  {result}"
        )


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        description="Run deterministic silent offscreen Vulkan simulation and verify PNG shots."
    )
    parser.add_argument(
        "--binary",
        type=Path,
        default=DEFAULT_BINARY,
        help=f"Path to emulator binary (default: {DEFAULT_BINARY})",
    )
    parser.add_argument(
        "--disc",
        type=Path,
        default=None,
        help="Path to disc image or extracted folder (auto-detected if omitted)",
    )
    parser.add_argument(
        "--out",
        type=Path,
        default=DEFAULT_OUT,
        help=f"Output directory for artifacts and summary.json (default: {DEFAULT_OUT})",
    )
    parser.add_argument(
        "--internal-res",
        type=int,
        default=1,
        help="Internal resolution multiplier (default: 1)",
    )
    parser.add_argument(
        "--hud-mode",
        type=int,
        default=-1,
        help="HUD mode passed via --hud-mode when >= 0 (default: -1)",
    )
    parser.add_argument(
        "--frames",
        type=int,
        default=DEFAULT_FRAMES,
        help=f"Number of frames to simulate (default: {DEFAULT_FRAMES})",
    )
    parser.add_argument(
        "--shots",
        default=DEFAULT_SHOTS,
        help=f"Comma-separated shot frame numbers (default: {DEFAULT_SHOTS})",
    )
    parser.add_argument(
        "--input",
        type=Path,
        default=None,
        help="Optional input script file (defaults to generating out/route.txt preset)",
    )
    parser.add_argument(
        "--matrix",
        action="store_true",
        help="Run option matrix (1x hud=1, 2x hud=3, 4x hud=4) in subdirs of --out",
    )
    return parser


def main(argv: list[str] | None = None) -> int:
    parser = build_parser()
    args = parser.parse_args(argv)

    if not args.binary.is_file():
        print(f"error: binary not found: {args.binary}", file=sys.stderr)
        return 2

    try:
        shot_frames = parse_shots_csv(args.shots)
    except ValueError as exc:
        print(f"error: invalid --shots value: {exc}", file=sys.stderr)
        return 2

    if args.frames <= 0:
        print(f"error: --frames must be positive, got {args.frames}", file=sys.stderr)
        return 2

    if args.internal_res <= 0:
        print(
            f"error: --internal-res must be positive, got {args.internal_res}",
            file=sys.stderr,
        )
        return 2

    disc_path = args.disc
    if disc_path is None:
        disc_path = auto_detect_disc(args.binary)
        if disc_path is None:
            print(
                "error: --disc is required (no disc auto-detected via BOF3_DISC or local files)",
                file=sys.stderr,
            )
            return 2
    elif not disc_path.exists():
        print(f"error: disc path not found: {disc_path}", file=sys.stderr)
        return 2

    if args.matrix:
        args.out.mkdir(parents=True, exist_ok=True)
        summaries: list[RunSummary] = []
        for label, res, hud in MATRIX_CONFIGS:
            summary = run_simulation(
                label=label,
                binary_path=args.binary,
                disc_path=disc_path,
                out_dir=args.out / label,
                internal_res=res,
                hud_mode=hud,
                frames=args.frames,
                shot_frames=shot_frames,
                input_file=args.input,
            )
            print_run_table(summary)
            summaries.append(summary)

        overall_passed = all(run.passed for run in summaries)
        print_matrix_table(summaries)
        matrix_payload = {
            "matrix": True,
            "passed": overall_passed,
            "runs": [asdict(run) for run in summaries],
        }
        (args.out / "summary.json").write_text(
            json.dumps(matrix_payload, indent=2) + "\n", encoding="utf-8"
        )
        return 0 if overall_passed else 1

    summary = run_simulation(
        label="single",
        binary_path=args.binary,
        disc_path=disc_path,
        out_dir=args.out,
        internal_res=args.internal_res,
        hud_mode=args.hud_mode,
        frames=args.frames,
        shot_frames=shot_frames,
        input_file=args.input,
    )
    print_run_table(summary)
    return 0 if summary.passed else 1


if __name__ == "__main__":
    sys.exit(main())
