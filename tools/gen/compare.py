#!/usr/bin/env python3

from __future__ import annotations

import argparse
import sys


def load(path: str) -> bytes:
    with open(path, "rb") as f:
        data = f.read()
    if not data.startswith(b"P6\n1024 512\n255\n"):
        sys.exit(f"{path}: not a 1024x512 VRAM dump")
    return data[len(b"P6\n1024 512\n255\n") :]


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("a")
    ap.add_argument("b")
    ap.add_argument("--rect", default="0,0,1024,512", help="x,y,w,h")
    ap.add_argument("--min", type=float, default=0.0)
    args = ap.parse_args()
    a, b = load(args.a), load(args.b)
    x0, y0, w, h = map(int, args.rect.split(","))
    same = 0
    for y in range(y0, y0 + h):
        row = (y * 1024 + x0) * 3
        for i in range(row, row + w * 3, 3):
            if all(a[i + c] >> 3 == b[i + c] >> 3 for c in range(3)):
                same += 1
    share = same / (w * h)
    print(f"{share:.4f} of {w}x{h} at ({x0},{y0}) match")
    sys.exit(0 if share >= args.min else 1)


if __name__ == "__main__":
    main()
