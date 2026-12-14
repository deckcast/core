#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The DeckCast authors
"""TEMP: finds the field that libmirage (a black-box check in CI) uses for the start of a later session in a
DiscJuggler image that core wrote. Remove it before the merge."""

import os
import struct
import subprocess
import sys
from pathlib import Path


def first_record(blob: bytes):
    """Gives the descriptor start and the offset Q (the index count) of the first track record of session 1."""
    size = struct.unpack_from("<I", blob, len(blob) - 4)[0]
    start = len(blob) - size
    pos = start + 2 + 2 + 4  # Session count, track count, lead.
    name_len = blob[pos + 24]
    return start, pos + 25 + name_len + 19 + 4 + 8


def run(check: str, path: Path, debug: bool = False) -> str:
    """Runs the check and gives its output."""
    env = dict(os.environ)
    if debug:
        env.update(G_MESSAGES_DEBUG="all", MIRAGE_CHECK_DEBUG="1")
    try:
        r = subprocess.run([check, str(path)], capture_output=True, text=True, env=env, timeout=3)
    except subprocess.TimeoutExpired:
        return "timeout"
    return f"exit {r.returncode}: " + (r.stdout + (r.stderr if debug else "")).strip()


def main() -> int:
    """Writes the variants and prints the ones that libmirage reads differently."""
    check, image, work = sys.argv[1], Path(sys.argv[2]), Path(sys.argv[3])
    work.mkdir(parents=True, exist_ok=True)
    blob = image.read_bytes()
    _, q = first_record(blob)
    end1 = q + 89 + 87  # The end of the record of session 1.
    q2 = end1 + 13 + 2 + 4 + 25 + blob[end1 + 13 + 2 + 4 + 24] + 19 + 4 + 8
    print("=== session 2 count", struct.unpack_from("<H", blob, end1 + 13)[0], "start", struct.unpack_from("<I", blob, q2 + 32)[0])
    base = run(check, image)
    print("=== base", base.replace("\n", " ; "))
    pregap, length, total = (struct.unpack_from("<I", blob, q2 + o)[0] for o in (2, 6, 36))
    desc = struct.unpack_from("<I", blob, len(blob) - 4)[0]
    data_end = len(blob) - desc
    print(f"=== pregap {pregap} length {length} total {total} data end {data_end}")
    gap = 11400 - pregap
    for sector in (0, 2048, 2336, 2352):
        for new_total in (total, total + gap):
            v = bytearray(blob)
            struct.pack_into("<I", v, q2 + 2, 11400)
            struct.pack_into("<I", v, q2 + 36, new_total)
            if sector:
                at = data_end - total * sector
                v[at:at] = bytes(gap * sector)
            path = work / "v.cdi"
            path.write_bytes(v)
            r = run(check, path)
            print(f"sector {sector} total {new_total}: {r.replace(chr(10), ' ; ')[:200]}")
            if sector == 2352 and new_total != total:
                print(run(check, path, debug=True)[-3000:])
    return 0


if __name__ == "__main__":
    sys.exit(main())
