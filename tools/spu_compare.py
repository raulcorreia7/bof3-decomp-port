#!/usr/bin/env python3
"""Compare two SPU register-write logs (lines "FRAME OFFSET VALUE", hex) from the reference
interpreter and from the port, aligned at the Nth key-on of a non-zero voice mask."""

import argparse
import sys

KEY_ON = (0x188, 0x18A)


def read(path):
    writes = []
    with open(path) as handle:
        for line in handle:
            parts = line.split()
            if len(parts) == 3 and parts[0] != "U":
                writes.append((int(parts[0]), int(parts[1], 16), int(parts[2], 16)))
    return writes


def normalise(writes):
    """Drop the sound-RAM transfer protocol (address, mode bits in SPUCNT): the port moves sound
    RAM through PsyZ's memory calls, so those writes are not part of the sound."""
    out, control = [], None
    for frame, offset, value in writes:
        if offset == 0x1A6:
            continue
        if offset == 0x1AA:
            value &= ~0x30
            if value == control:
                continue
            control = value
        out.append((frame, offset, value))
    return out


IDLE_HEAD = [(0x18C, 0), (0x18E, 0), (0x188, 0), (0x18A, 0)]


def drop_idle_flushes(writes):
    """Drop the per-tick flush of key-off, key-on and reverb masks when it changes nothing: the
    number of those depends on how many ticks fit in a frame, not on the sound."""
    out, index, reverb = [], 0, None
    while index < len(writes):
        block = [(w[1], w[2]) for w in writes[index : index + 6]]
        if (
            len(block) == 6
            and block[:4] == IDLE_HEAD
            and block[4][0] == 0x198
            and block[5] == (0x19A, 0)
            and (reverb is None or block[4][1] == reverb)
        ):
            reverb = block[4][1]
            index += 6
            continue
        if writes[index][1] == 0x198:
            reverb = writes[index][2]
        out.append(writes[index])
        index += 1
    return out


def anchor(writes, nth):
    seen = 0
    for index, (_, offset, value) in enumerate(writes):
        if offset in KEY_ON and value not in (0, 0xFFFF):
            seen += 1
            if seen == nth:
                return index
    sys.exit(f"fewer than {nth} key-ons in a log")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("reference")
    parser.add_argument("port")
    parser.add_argument("--keyon", type=int, default=1, help="align at this key-on (default 1)")
    parser.add_argument(
        "--lead", type=int, default=0, help="writes before the key-on to compare too"
    )
    parser.add_argument("--context", type=int, default=6)
    parser.add_argument("--count", type=int, default=1, help="differences to print")
    parser.add_argument(
        "--frames", action="store_true", help="the frame offset must stay constant too"
    )
    parser.add_argument("--raw", action="store_true", help="keep the transfer writes")
    args = parser.parse_args()

    ref, port = read(args.reference), read(args.port)
    if not args.raw:
        ref, port = drop_idle_flushes(normalise(ref)), drop_idle_flushes(normalise(port))
    start = [max(anchor(w, args.keyon) - args.lead, 0) for w in (ref, port)]
    tail_ref, tail_port = ref[start[0] :], port[start[1] :]
    delta = tail_port[0][0] - tail_ref[0][0]
    print(
        f"aligned at key-on {args.keyon}: reference frame {tail_ref[0][0]}, port frame {tail_port[0][0]}"
    )
    shown = same = 0
    for index, (r, p) in enumerate(zip(tail_ref, tail_port, strict=False)):
        if r[1:] == p[1:] and (not args.frames or r[0] + delta == p[0]):
            if shown == 0:
                same = index + 1
            continue
        shown += 1
        low = max(index - args.context, 0)
        print(
            f"write {index}: reference frame {r[0]} offset {r[1]:03x} value {r[2]:04x}; port frame {p[0]} offset {p[1]:03x} value {p[2]:04x}"
        )
        for k in range(low, min(index + args.context, len(tail_ref), len(tail_port))):
            a, b = tail_ref[k], tail_port[k]
            mark = "  " if (a[1:] == b[1:]) else "! "
            print(
                f"  {mark}ref {a[0]:6d} {a[1]:03x} {a[2]:04x}   port {b[0]:6d} {b[1]:03x} {b[2]:04x}"
            )
        if shown >= args.count:
            break
    else:
        print(
            f"identical for {min(len(tail_ref), len(tail_port))} writes (reference {len(tail_ref)}, port {len(tail_port)})"
        )
    print(f"identical prefix: {same if shown else min(len(tail_ref), len(tail_port))} writes")


if __name__ == "__main__":
    main()
