#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Checks the HFS reader against genisoimage, which is a black box here.

The script makes a source tree with many files (so that the catalog B-tree
has index nodes and more than one leaf node), nested folders and files of
different sizes. The unit tests check the Mac Roman names, because genisoimage
cannot take UTF-8 names for HFS. genisoimage writes the tree as a hybrid CD
image: ISO 9660 with Rock Ridge, and HFS in an Apple partition map.
"dc_disc_image hfs-files" lists the HFS volume, and the list must be the same
as the source tree: the same paths, types, sizes and hashes. The "Desktop DB"
and "Desktop DF" files that genisoimage adds for the Finder are not part of
the source tree.

Usage: hfs_check.py DC_DISC_IMAGE WORK_FOLDER
"""

import os
import pathlib
import random
import subprocess
import sys


def fnv1a(data: bytes) -> str:
    """Gives the FNV-1a 64-bit hash of data as 16 hexadecimal digits."""
    h = 0xCBF29CE484222325
    for b in data:
        h = ((h ^ b) * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
    return f"{h:016x}"


def make_tree(root: pathlib.Path) -> None:
    """Makes the source tree: a large folder, nested folders and files of different sizes."""
    rng = random.Random(1904)
    many = root / "Many Files"
    many.mkdir()
    for i in range(400):
        (many / f"file {i:03d}.dat").write_bytes(rng.randbytes(rng.randrange(0, 5000)))
    deep = root / "Projects" / "2026" / "Disc" / "Art"
    deep.mkdir(parents=True)
    (deep / "cover.bin").write_bytes(rng.randbytes(700000))
    (root / "Projects" / "notes.txt").write_bytes(b"notes\n")
    (root / "Cafe Music").mkdir()
    (root / "Cafe Music" / "Track List.txt").write_bytes(b"one\ntwo\n")
    (root / "empty").write_bytes(b"")
    (root / "ReadMe").write_bytes(b"hello mac\n")


def list_tree(root: pathlib.Path) -> list[str]:
    """Lists the source tree in the format of "dc_disc_image hfs-files"."""
    lines = []
    for folder, folders, files in os.walk(root):
        for name in folders + files:
            path = pathlib.Path(folder) / name
            rel = "/" + path.relative_to(root).as_posix()
            if path.is_dir():
                lines.append(f"{rel}\td")
            else:
                data = path.read_bytes()
                lines.append(f"{rel}\tf\t{len(data)}\t{fnv1a(data)}")
    return sorted(lines)


def main() -> int:
    """Makes the tree and the hybrid image, and compares the two lists."""
    tool, work = sys.argv[1], pathlib.Path(sys.argv[2])
    src = work / "src"
    src.mkdir(parents=True)
    make_tree(src)
    iso = work / "hybrid.iso"
    subprocess.run(["genisoimage", "-quiet", "-hfs", "-r", "-J", "-V", "HYBRID", "-o", str(iso), str(src)], check=True)
    listed = subprocess.run([tool, "hfs-files", str(iso)], check=True, capture_output=True, text=True).stdout
    got = sorted(line for line in listed.splitlines() if not line.startswith(("/Desktop DB\t", "/Desktop DF\t")))
    want = list_tree(src)
    if got == want:
        print(f"ok: {len(got)} entries are the same")
        return 0
    for line in sorted(set(want) - set(got)):
        print(f"missing: {line}")
    for line in sorted(set(got) - set(want)):
        print(f"extra:   {line}")
    return 1


if __name__ == "__main__":
    sys.exit(main())
