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
    r = subprocess.run([check, str(path)], capture_output=True, text=True, env=env)
    return f"exit {r.returncode}: " + (r.stdout + (r.stderr if debug else "")).strip()


def main() -> int:
    """Writes the variants and prints the ones that libmirage reads differently."""
    check, image, work = sys.argv[1], Path(sys.argv[2]), Path(sys.argv[3])
    work.mkdir(parents=True, exist_ok=True)
    blob = image.read_bytes()
    _, q = first_record(blob)
    ext = q + 89
    zeros = [o for o in range(q + 10, ext + 87) if blob[o] == 0 and not (q + 32 <= o < q + 40) and not (q + 56 <= o < q + 60)]
    # Pattern: each zero byte gets a distinct value, so the debug messages show which byte each field reads.
    pattern = bytearray(blob)
    for k, o in enumerate(zeros):
        pattern[o] = 0x20 + (k % 0xD0)
    p = work / "pattern.cdi"
    p.write_bytes(pattern)
    print("=== zero offsets from Q:", [(o - q, hex(pattern[o])) for o in zeros])
    out = run(check, p, True)
    print("\n".join(x.split("CDI-Parser: ", 1)[-1][:120] for x in out.splitlines() if "CDI-Parser" in x)[:8000])
    base = run(check, image)
    print("=== base", base.replace("\n", " ; "))
    for value in (11650, 11800, 11250, 11400):
        for o in zeros:
            if o + 4 > len(blob):
                continue
            v = bytearray(blob)
            struct.pack_into("<I", v, o, value)
            path = work / f"v-{value}-{o - q}.cdi"
            path.write_bytes(v)
            r = run(check, path)
            if r != base:
                print(f"Q+{o - q} = {value}: {r.replace(chr(10), ' ; ')[:240]}")
            path.unlink()
    return 0


if __name__ == "__main__":
    sys.exit(main())
