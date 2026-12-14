#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The DeckCast authors
"""TEMP: makes variants of the track record tail of a DiscJuggler image that core wrote, and runs the black-box
libmirage check on each variant. It finds the layout that libmirage reads. Remove it before the merge."""

import struct
import subprocess
import sys
from pathlib import Path


def parse(path: Path):
    """Reads the data area and the parts of each track record of an image that core wrote."""
    blob = path.read_bytes()
    size = struct.unpack_from("<I", blob, len(blob) - 4)[0]
    start = len(blob) - size
    data, d = blob[:start], blob[start:]
    pos = 0
    sessions = []
    (count,) = struct.unpack_from("<H", d, pos)
    pos += 2
    for _ in range(count):
        (tracks,) = struct.unpack_from("<H", d, pos)
        pos += 2
        records = []
        for _ in range(tracks):
            pos += 4  # The leading value (0).
            name_len = d[pos + 24]
            q = pos + 25 + name_len + 19 + 4 + 8
            records.append(d[pos:q + 89])  # From the first mark to Q+89.
            pos = q + 89 + 9
        pos += 13
        sessions.append(records)
    return data, sessions


def build(data: bytes, sessions, lead: bytes, tail: bytes, trailer: bytes, final: bytes) -> bytes:
    """Writes the image again with the leading block, the tail and the session trailer of a variant."""
    d = bytearray(struct.pack("<H", len(sessions)))
    for records in sessions:
        d += struct.pack("<H", len(records))
        for r in records:
            d += lead + r + tail
        d += trailer
    d += final
    d += struct.pack("<I", 0x80000006)
    d += struct.pack("<I", len(d) + 4)
    return data + bytes(d)


def main() -> int:
    """Runs each variant of each image and prints the result of the check."""
    check, out = sys.argv[1], Path(sys.argv[2])
    ext = bytes(78)
    variants = {
        "now": (bytes(4), bytes(9), bytes(13), b""),
        "ext78": (bytes(4), bytes(5) + b"\xff" * 4 + ext, bytes(13), b""),
        "ext78+lead12": (struct.pack("<I", 1) + bytes(8), bytes(5) + b"\xff" * 4 + ext, bytes(13), b""),
        "tail99": (bytes(4), bytes(99), bytes(13), b""),
        "tail99ff": (bytes(4), bytes(5) + b"\xff" * 4 + ext + bytes(12), bytes(13), b""),
        "tail90": (bytes(4), bytes(5) + b"\xff" * 4 + ext + bytes(3), bytes(13), b""),
        "tail99-tr1": (bytes(4), bytes(99), bytes(1), b""),
        "tail99ff-tr1": (bytes(4), bytes(5) + b"\xff" * 4 + ext + bytes(12), bytes(1), b""),
        "tail99ff-tr0": (bytes(4), bytes(5) + b"\xff" * 4 + ext + bytes(12), b"", b""),
    }
    for image in sorted(out.glob("*.cdi")):
        data, sessions = parse(image)
        for name, (lead, tail, trailer, final) in variants.items():
            variant = image.with_name(f"{image.stem}-{name}.cdi.probe")
            target = variant.with_suffix("")
            target = target.with_name(target.name)  # Ends in .cdi.
            target.write_bytes(build(data, sessions, lead, tail, trailer, final))
            r = subprocess.run([check, str(target)], capture_output=True, text=True)
            lines = [x for x in (r.stdout + r.stderr).splitlines() if "CRITICAL" in x or "Invalid" in x or "mismatch" in x]
            print(f"{image.name:16} {name:14} exit {r.returncode}  {' | '.join(lines)[:300]}")
            print("    " + r.stdout.strip().replace("\n", " ; ")[:300])
            target.unlink()
    return 0


if __name__ == "__main__":
    sys.exit(main())
