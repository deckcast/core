#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Checks the ARJ reader against the arj program (ARJ 3.10 for Linux), a black box here.

arj makes archives of one source tree with each method (0 stored, 1 to 3 LZH,
4 fast), and a self-extracting archive. The tree has nested folders, an empty
file, random data, text, runs of one byte, a large file and 500 small files.
"dc_disc_image archive-files" lists each archive, and its files must be the
files of the tree: the same paths, sizes and hashes. Its first line must give
"ARJ".

Usage: arj_check.py DC_DISC_IMAGE WORK_FOLDER
"""

import pathlib
import random
import shutil
import subprocess
import sys

# (name, arj arguments)
ARCHIVES = [
    ("m0", ["-m0"]),
    ("m1", ["-m1"]),
    ("m2", ["-m2"]),
    ("m3", ["-m3"]),
    ("m4", ["-m4"]),
    ("m1-max", ["-m1", "-jm"]),
    ("sfx", ["-m1", "-je"]),
]

WORDS = [b"disc ", b"track ", b"sector ", b"archive ", b"\r\n", b"ARJ ", b"folder "]


def fnv1a(data: bytes) -> str:
    """Gives the FNV-1a 64-bit hash of data as 16 hexadecimal digits."""
    h = 0xCBF29CE484222325
    for b in data:
        h = ((h ^ b) * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
    return f"{h:016x}"


def text(rng: random.Random, size: int) -> bytes:
    """Gives text of words, with some random bytes."""
    out = bytearray()
    while len(out) < size:
        out += rng.randbytes(1) if rng.randrange(9) == 0 else WORDS[rng.randrange(len(WORDS))]
    return bytes(out[:size])


def make_tree(root: pathlib.Path) -> None:
    """Makes the source tree."""
    rng = random.Random(1991)
    (root / "README.TXT").write_bytes(b"ARJ test archive\r\n")
    (root / "empty").write_bytes(b"")
    (root / "random.bin").write_bytes(rng.randbytes(100_000))
    (root / "text.txt").write_bytes(text(rng, 300_000))
    (root / "runs.bin").write_bytes(bytes(rng.randrange(3) for _ in range(5000)) * 40)
    (root / "large.bin").write_bytes(text(rng, 2_000_000) + rng.randbytes(500_000))
    deep = root / "Folder" / "Sub" / "deeper"
    deep.mkdir(parents=True)
    (deep / "deep.txt").write_bytes(text(rng, 10_000))
    many = root / "many"
    many.mkdir()
    for i in range(500):
        (many / f"f{i:04d}.dat").write_bytes(text(rng, rng.randrange(0, 3000)))


def tree_lines(root: pathlib.Path) -> set[str]:
    """Gives the lines of the files of the source tree."""
    lines = set()
    for path in root.rglob("*"):
        if path.is_file():
            data = path.read_bytes()
            lines.add(f"/{path.relative_to(root).as_posix()}\tf\t{len(data)}\t{fnv1a(data)}")
    return lines


def main() -> int:
    """Makes each archive, lists it with dc_disc_image and compares it with the source tree."""
    if len(sys.argv) != 3:
        print(__doc__)
        return 2
    tool = sys.argv[1]
    work = pathlib.Path(sys.argv[2]).resolve()
    shutil.rmtree(work, ignore_errors=True)
    src = work / "src"
    src.mkdir(parents=True)
    make_tree(src)
    expected = tree_lines(src)
    ok = True
    for name, args in ARCHIVES:
        archive = work / f"{name}.arj"
        made = subprocess.run(["arj", "a", "-r", "-y", *args, str(archive), "*"], cwd=src, capture_output=True,
                              check=False)
        if made.returncode != 0:
            print(f"{name}: arj failed: {made.stdout.decode(errors='replace')[-400:]}")
            ok = False
            continue
        if not archive.exists():
            found = sorted(work.glob(f"{name}.*"))
            archive = found[0] if found else archive
        out = subprocess.run([tool, "archive-files", str(archive)], capture_output=True, check=False)
        if out.returncode != 0:
            print(f"{name}: dc_disc_image failed: {out.stderr.decode(errors='replace').strip()}")
            ok = False
            continue
        lines = [line for line in out.stdout.decode("utf-8").split("\n") if line]
        got = {line for line in lines[1:] if "\tf\t" in line}
        if not lines[0].startswith("ARJ") or got != expected:
            print(f"{name}: DIFFERENT (first line {lines[0]!r})")
            for line in sorted(expected - got)[:20]:
                print(f"  missing: {line}")
            for line in sorted(got - expected)[:20]:
                print(f"  extra:   {line}")
            ok = False
            continue
        print(f"{name}: OK ({len(got)} files, {archive.name}, {archive.stat().st_size} bytes)")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
