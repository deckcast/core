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
    places = list(range(end1, q2 + 176 + 12))
    base = run(check, image)
    print("=== base", base.replace("\n", " ; "))
    for value in (11400, 11550, 11800, 150, 0):
        for o in places:
            if o + 4 > len(blob) - 8:
                continue
            v = bytearray(blob)
            struct.pack_into("<I", v, o, value)
            path = work / f"v-{value}-{o}.cdi"
            path.write_bytes(v)
            r = run(check, path)
            path.unlink()
            lines = r.split("\n")
            moved = [ln for ln in lines if ln.startswith("2 ") and " 550 " not in ln]
            if r.startswith("exit 0") and moved:
                print(f"S1end+{o - end1} (Q2+{o - q2}) = {value}: {r.replace(chr(10), ' ; ')[:200]}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
