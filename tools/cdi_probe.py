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


def ext_template() -> bytes:
    """Gives the 87 bytes after Q+89 with the values that libmirage expects: 5 bytes, the flag FFFFFFFF and the 78-byte
    extension."""
    t = bytearray(87)
    t[1:9] = b"\xff" * 8
    t[9], t[13], t[17], t[21], t[25], t[26] = 1, 0x80, 2, 0x10, 0x44, 0xAC
    t[71:75] = b"\xff" * 4
    return bytes(t)


def build_disc(data: bytes, sessions, values: bool, gap: int, lead_after: int) -> bytes:
    """Writes the layout that libmirage reads. A session starts with its track count and 4 zero bytes (the first
    session) or 5 zero bytes (the other sessions); later tracks start with a 4-byte zero value. Each track ends with
    the 87-byte extension, the last track of a session with 12 more bytes. The disc block follows. With values, the
    disc block has the track count, the capacity, the medium, the disc length and a volume ID."""
    d = bytearray(struct.pack("<H", len(sessions)))
    mark = b"\x00\x00\x01\x00\x00\x00\xff\xff\xff\xff"
    name = b""
    tracks = 0
    end = 0
    for k, records in enumerate(sessions):
        d += struct.pack("<H", len(records))
        for i, r in enumerate(records):
            name = r[25:25 + r[24]]
            lead = bytes(lead_after) if k and i == 0 else bytes(4)
            d += lead + r + ext_template()
            tracks += 1
            end = end_of(r)
        d += bytes(12 if k + 1 == len(sessions) else gap)
    d += struct.pack("<H", 0) + bytes(5) + mark + mark
    d += bytes([0, 0, 0, tracks if values else 0])
    d += bytes([len(name)]) + name
    post = bytearray(35)
    post[11], post[22] = 2, 0x80
    if values:
        struct.pack_into("<I", post, 23, end)
        struct.pack_into("<H", post, 29, 0x98)
        struct.pack_into("<I", post, 31, end)
    d += post
    label = b"PROBE" if values else b""
    d += bytes([len(label)]) + label
    d += bytes([0, 1, 0, 0, 0, 1, 0, 0, 0])
    d += bytes(13) + bytes(4) + bytes(4) + bytes(8)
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
    fields = {f"G{g}-L{l}": (True, g, l) for g in (12, 13) for l in (4, 5)}
    debug = set(fields)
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
        jobs += [(n, lambda v=v: build_disc(data, sessions, *v)) for n, v in fields.items()]
        for name, make in jobs:
            variant = image.with_name(f"{image.stem}-{name}.cdi.probe")
            target = variant.with_suffix("")
            target = target.with_name(target.name)  # Ends in .cdi.
            target.write_bytes(make())
            r = subprocess.run([check, str(target)], capture_output=True, text=True)
            lines = [x for x in (r.stdout + r.stderr).splitlines() if "CRITICAL" in x or "Invalid" in x or "mismatch" in x]
            print(f"{image.name:16} {name:14} exit {r.returncode}  {' | '.join(lines)[:300]}")
            print("    " + r.stdout.strip().replace("\n", " ; ")[:300])
            if name in debug:
                env = dict(os.environ, G_MESSAGES_DEBUG="all", MIRAGE_CHECK_DEBUG="1")
                r = subprocess.run([check, str(target)], capture_output=True, text=True, env=env)
                shown = [x.split("CDI-Parser: ", 1)[-1].strip()[:90] for x in (r.stdout + r.stderr).splitlines()
                         if "CDI-Parser" in x and "field [" not in x]
                if any("disc block" in x for x in shown):
                    shown = shown[next(i for i, x in enumerate(shown) if "disc block" in x):]
                print("      " + " / ".join(shown)[:2500])
            target.unlink()
    return 0


if __name__ == "__main__":
    sys.exit(main())
