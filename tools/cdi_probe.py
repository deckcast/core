#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The DeckCast authors
"""TEMP: makes variants of the track record tail of a DiscJuggler image that core wrote, and runs the black-box
libmirage check on each variant. It finds the layout that libmirage reads. Remove it before the merge."""

import os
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


def build(data: bytes, sessions, lead: bytes, tail: bytes, trailer: bytes, final: bytes, first=None) -> bytes:
    """Writes the image again with the leading block, the tail and the session trailer of a variant. With first,
    the first track of each session gets that leading block."""
    d = bytearray(struct.pack("<H", len(sessions)))
    for records in sessions:
        d += struct.pack("<H", len(records))
        for i, r in enumerate(records):
            d += (first if first is not None and i == 0 else lead) + r + tail
        d += trailer
    d += final
    d += struct.pack("<I", 0x80000006)
    d += struct.pack("<I", len(d) + 4)
    return data + bytes(d)


def end_of(record: bytes) -> int:
    """Gives the sector after the track of a record: its start plus its length (Q+32 and Q+6)."""
    q = len(record) - 89
    start = struct.unpack_from("<I", record, q + 32)[0]
    length = struct.unpack_from("<I", record, q + 6)[0]
    return start + length


def build_short(data: bytes, sessions, session_type: int, trailer_size: int, drop_mark: bool) -> bytes:
    """Writes the image with a track tail of 89 bytes after Q+89: 5 bytes, the flag FFFFFFFF, 78 bytes and 2 bytes
    (the session type and 0). The next record follows with no leading block. With drop_mark, the tail is 99 bytes
    (the 12 bytes have the session type, "not the last track" and the end address) and the next record starts at its
    second mark. After the last track of a session comes a zero trailer of trailer_size bytes."""
    d = bytearray(struct.pack("<H", len(sessions)))
    for records in sessions:
        d += struct.pack("<H", len(records))
        d += bytes(4)
        for i, r in enumerate(records):
            last = i + 1 == len(records)
            body = r[10:] if drop_mark and i > 0 else r
            d += body + bytes(5) + b"\xff" * 4 + bytes(78)
            if drop_mark and not last:
                block = bytearray(12)
                block[0] = session_type
                block[6] = 1
                struct.pack_into("<I", block, 8, end_of(r))
                d += block
            else:
                d += bytes([session_type, 0])
            if last:
                d += bytes(trailer_size)
    d += struct.pack("<I", 0x80000006)
    d += struct.pack("<I", len(d) + 4)
    return data + bytes(d)


def main() -> int:
    """Runs each variant of each image and prints the result of the check."""
    check, out = sys.argv[1], Path(sys.argv[2])
    ext = bytes(78)
    pattern = bytes(range(0x20, 0x20 + 90))
    lead1 = struct.pack("<I", 1) + bytes(8)
    leadff = b"\xff" * 12
    ff78 = bytes(5) + b"\xff" * 4 + ext
    # name: (lead, tail, trailer, final, first lead)
    variants = {}
    fields = {"X2-t2-tr13": (2, 13, False), "X2-t0-tr13": (0, 13, False), "X2-t2-tr23": (2, 23, False),
              "X2-t0-tr23": (0, 23, False), "A-t2-tr23": (2, 23, True), "A-t2-tr13": (2, 13, True)}
    debug = set(fields)
    keep = ("Loading", "number of", "track mode", "track start", "track length", "session type", "not the last",
            "address", "mismatch", "Invalid", "CRITICAL", "medium type", "index ")
    old_variants = {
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
        jobs = [(n, lambda v=v: build(data, sessions, *v[:4], v[4])) for n, v in variants.items()]
        jobs += [(n, lambda v=v: build_short(data, sessions, *v)) for n, v in fields.items()]
        for name, make in jobs:
            variant = image.with_name(f"{image.stem}-{name}.cdi.probe")
            target = variant.with_suffix("")
            target = target.with_name(target.name)  # Ends in .cdi.
            target.write_bytes(make())
            r = subprocess.run([check, str(target)], capture_output=True, text=True)
            lines = [x for x in (r.stdout + r.stderr).splitlines() if "CRITICAL" in x or "Invalid" in x or "mismatch" in x]
            print(f"{image.name:16} {name:14} exit {r.returncode}  {' | '.join(lines)[:300]}")
            print("    " + r.stdout.strip().replace("\n", " ; ")[:300])
            if name in debug and "in.cdi" not in image.name:
                env = dict(os.environ, G_MESSAGES_DEBUG="all", MIRAGE_CHECK_DEBUG="1")
                r = subprocess.run([check, str(target)], capture_output=True, text=True, env=env)
                shown = [x.split("CDI-Parser: ", 1)[-1][:120] for x in (r.stdout + r.stderr).splitlines()
                         if "CDI-Parser" in x and any(k in x for k in keep)]
                for x in shown[:80]:
                    print("      " + x)
            target.unlink()
    return 0


if __name__ == "__main__":
    sys.exit(main())
