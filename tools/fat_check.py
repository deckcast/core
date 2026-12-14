#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Checks the FAT reader against mkfs.fat and mtools, which are black boxes here.

For FAT12, FAT16 and FAT32, mkfs.fat makes an empty volume with a label, and
mcopy (mtools) copies a source tree into it: long and short names, names
with letters that are not ASCII, nested folders, an empty file and files of
many clusters. "dc_disc_image fat-files" lists the volume, and the list must
be the same as the source tree: the same paths, types, sizes and hashes. Its
first line must give the FAT type and the label.

Usage: fat_check.py DC_DISC_IMAGE WORK_FOLDER
"""

import os
import pathlib
import random
import shutil
import subprocess
import sys

VOLUMES = [
    # (FAT type, mkfs.fat size in KiB, extra mkfs.fat arguments)
    ("FAT12", 1440, []),
    ("FAT16", 65536, []),
    ("FAT32", 102400, ["-s", "1"]),
]


def fnv1a(data: bytes) -> str:
    """Gives the FNV-1a 64-bit hash of data as 16 hexadecimal digits."""
    h = 0xCBF29CE484222325
    for b in data:
        h = ((h ^ b) * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
    return f"{h:016x}"


def make_tree(root: pathlib.Path, big: bool) -> None:
    """Makes the source tree. big adds files of many clusters, which do not fit on a floppy."""
    rng = random.Random(1980)
    (root / "README.TXT").write_bytes(b"FAT test volume\r\n")
    (root / "lower.txt").write_bytes(rng.randbytes(700))
    (root / "A long file name with spaces.data").write_bytes(rng.randbytes(3000))
    (root / "Grüße äöü.txt").write_bytes(rng.randbytes(42))
    (root / "empty.bin").write_bytes(b"")
    deep = root / "Folder One" / "Sub Folder" / "DEEPER"
    deep.mkdir(parents=True)
    (deep / "deep file.txt").write_bytes(rng.randbytes(5000))
    many = root / "MANY"
    many.mkdir()
    for i in range(120):
        (many / f"file number {i:03d}.dat").write_bytes(rng.randbytes(rng.randrange(0, 900)))
    if big:
        (root / "large.bin").write_bytes(rng.randbytes(3_000_000))
        (root / "Folder One" / "medium.bin").write_bytes(rng.randbytes(400_000))


def tree_lines(root: pathlib.Path) -> set[str]:
    """Gives the lines that dc_disc_image writes for the source tree."""
    lines = set()
    for path in root.rglob("*"):
        rel = "/" + path.relative_to(root).as_posix()
        if path.is_dir():
            lines.add(f"{rel}\td")
        else:
            data = path.read_bytes()
            lines.add(f"{rel}\tf\t{len(data)}\t{fnv1a(data)}")
    return lines


def main() -> int:
    """Makes each volume, lists it with dc_disc_image and compares it with the source tree."""
    if len(sys.argv) != 3:
        print(__doc__)
        return 2
    tool = sys.argv[1]
    work = pathlib.Path(sys.argv[2])
    if work.exists():
        shutil.rmtree(work)
    work.mkdir(parents=True)
    env = dict(os.environ, MTOOLS_SKIP_CHECK="1", LC_ALL="C.UTF-8")
    failures = 0
    for fat, kib, extra in VOLUMES:
        src = work / f"src-{fat}"
        src.mkdir()
        make_tree(src, fat != "FAT12")
        image = work / f"{fat}.img"
        subprocess.run(["mkfs.fat", "-C", "-F", fat[3:], "-n", f"DUB {fat}", *extra, str(image), str(kib)],
                       check=True, capture_output=True)
        items = sorted(str(p) for p in src.iterdir())
        subprocess.run(["mcopy", "-s", "-Q", "-i", str(image), *items, "::/"], check=True, env=env)
        out = subprocess.run([tool, "fat-files", str(image)], capture_output=True, check=False)
        if out.returncode != 0:
            print(f"{fat}: dc_disc_image failed: {out.stderr.decode(errors='replace')}")
            failures += 1
            continue
        lines = out.stdout.decode("utf-8").splitlines()
        head = f"{fat}\tDUB {fat}"
        got = set(lines[1:])
        expected = tree_lines(src)
        if lines[0] != head or got != expected:
            failures += 1
            print(f"{fat}: DIFFERENT (first line {lines[0]!r}, expected {head!r})")
            for line in sorted(expected - got)[:20]:
                print(f"  missing: {line}")
            for line in sorted(got - expected)[:20]:
                print(f"  extra:   {line}")
        else:
            print(f"{fat}: OK ({len(got)} entries)")
    print("All FAT volumes agree" if failures == 0 else f"{failures} volumes differ")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
