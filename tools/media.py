"""PNG screenshot and WAV audio inspection helpers for simulation runs."""

from __future__ import annotations

import math
import struct
import wave
import zlib
from dataclasses import dataclass
from pathlib import Path
from typing import Any

PNG_SIGNATURE = b"\x89PNG\r\n\x1a\n"
SAMPLE_GRID_SIDE = 128

MIN_MEAN_LUMA = 1.0
MIN_UNIQUE_RATIO = 0.001
MIN_SCENE_DIFF_RATIO = 0.005
MIN_SCENE_MEAN_DIFF = 0.1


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


def wav_rms(path: Path) -> float:
    with wave.open(str(path), "rb") as w:
        data = w.readframes(w.getnframes())
    count = len(data) // 2
    if count == 0:
        return 0.0
    samples = struct.unpack(f"<{count}h", data[: count * 2])
    return math.sqrt(sum(v * v for v in samples) / count)


def compare_vram_ppm(a_path: Path, b_path: Path, rect: str = "0,0,1024,512") -> tuple[float, str]:
    """Return the 5-bit-per-channel pixel match share and summary for two 1024x512 PPM dumps."""
    hdr = b"P6\n1024 512\n255\n"

    def load_ppm(path: Path) -> bytes:
        data = path.read_bytes()
        if not data.startswith(hdr):
            raise ValueError(f"{path}: not a 1024x512 VRAM dump")
        return data[len(hdr) :]

    a, b = load_ppm(a_path), load_ppm(b_path)
    x0, y0, w, h = map(int, rect.split(","))
    same = 0
    for y in range(y0, y0 + h):
        row = (y * 1024 + x0) * 3
        for i in range(row, row + w * 3, 3):
            if (
                (a[i] >> 3) == (b[i] >> 3)
                and (a[i + 1] >> 3) == (b[i + 1] >> 3)
                and (a[i + 2] >> 3) == (b[i + 2] >> 3)
            ):
                same += 1
    share = same / (w * h)
    return share, f"{share:.4f} of {w}x{h} at ({x0},{y0}) match"
