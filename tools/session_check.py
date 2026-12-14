#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Checks the search for earlier disc sessions against sessions that genisoimage writes, which is a black box here.

genisoimage writes three sessions of one disc:

1. a.bin, docs/b.txt and gone.bin.
2. With -C and -M: the files of session 1 and a new docs/b.txt and c.bin.
3. With -C and no -M (no files of the earlier sessions): a new a.bin and
   only.bin.

The sessions are put in one user-data image at their start blocks. Then
"dc_disc_image sessions" must find the three volumes, and give the files of
the earlier sessions that session 3 does not have or has with other data,
each with its size and hash.

Usage: session_check.py DC_DISC_IMAGE WORK_FOLDER
"""

import pathlib
import random
import shutil
import subprocess
import sys

BLOCK = 2048
GAP = 11400


def fnv1a(data: bytes) -> str:
    """Gives the FNV-1a 64-bit hash of data as 16 hexadecimal digits."""
    h = 0xCBF29CE484222325
    for b in data:
        h = ((h ^ b) * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
    return f"{h:016x}"


def write_tree(folder: pathlib.Path, files: dict[str, bytes]) -> None:
    """Writes files into a new folder."""
    folder.mkdir(parents=True)
    for name, data in files.items():
        path = folder / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)


def session(work: pathlib.Path, n: int, files: dict[str, bytes], disc: pathlib.Path, last: int | None,
            merge: bool) -> int:
    """Writes a session with genisoimage at the end of the disc plus the gap, appends it, and gives its start."""
    tree = work / f"s{n}"
    write_tree(tree, files)
    out = work / f"s{n}.iso"
    args = ["genisoimage", "-quiet", "-R", "-J", "-V", f"SESSION{n}", "-o", str(out)]
    start = 0
    if last is not None:
        start = disc.stat().st_size // BLOCK + GAP
        args += ["-C", f"{last},{start}"]
        if merge:
            args += ["-M", str(disc)]
    subprocess.run(args + [str(tree)], check=True, stderr=subprocess.DEVNULL)
    data = out.read_bytes()
    with disc.open("ab") as f:
        f.write(bytes(start * BLOCK - (disc.stat().st_size if disc.exists() else 0)))
        f.write(data)
    return start


def main() -> int:
    """Writes the disc, runs dc_disc_image, and compares the lines."""
    tool, work = sys.argv[1], pathlib.Path(sys.argv[2])
    shutil.rmtree(work, ignore_errors=True)
    work.mkdir(parents=True)
    rng = random.Random(2026)
    a1 = rng.randbytes(30000)
    b1 = b"old text\n"
    gone = rng.randbytes(9000)
    b2 = b"the new text of b\n"
    c2 = rng.randbytes(500)
    a3 = rng.randbytes(1234)
    only = rng.randbytes(700)
    disc = work / "disc.img"
    s1 = session(work, 1, {"a.bin": a1, "docs/b.txt": b1, "gone.bin": gone}, disc, None, False)
    s2 = session(work, 2, {"docs/b.txt": b2, "c.bin": c2}, disc, s1, True)
    s3 = session(work, 3, {"a.bin": a3, "only.bin": only}, disc, s2, False)

    def line(n: int, how: str, path: str, data: bytes) -> str:
        """Gives the line that dc_disc_image must write for a file."""
        return f"{n}\t{how}\t{path}\tf\thigh\t{len(data)}\t{fnv1a(data)}"

    expected = [
        f"session\t1\t{s1}",
        f"session\t2\t{s2}",
        f"session\t3\t{s3}",
        line(1, "deleted", "/docs/b.txt", b1),
        line(2, "replaced", "/a.bin", a1),
        line(2, "deleted", "/c.bin", c2),
        line(2, "deleted", "/docs/b.txt", b2),
        line(2, "deleted", "/gone.bin", gone),
    ]
    result = subprocess.run([tool, "sessions", str(disc)], capture_output=True, text=True, check=False)
    if result.returncode != 0:
        print(f"dc_disc_image failed: {result.stderr}")
        return 1
    got = result.stdout.splitlines()
    # Keep the number and the start of each session line: the volume sizes are genisoimage's choice.
    got = ["\t".join(x.split("\t")[:3]) if x.startswith("session\t") else x for x in got]
    if got != expected:
        print("Expected:\n" + "\n".join(expected) + "\nGot:\n" + "\n".join(got))
        return 1
    print(f"OK: 3 sessions, {len(expected) - 3} files of earlier sessions")
    return 0


if __name__ == "__main__":
    sys.exit(main())
