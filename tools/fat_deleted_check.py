#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Checks the deleted-file scan of the FAT reader against mkfs.fat and mtools, which are black boxes here.

For FAT12, FAT16 and FAT32, mkfs.fat makes an empty volume, and mcopy
(mtools) copies a source tree into it. Then mdel deletes some files and
mdeltree deletes a folder with its files. "dc_disc_image fat-deleted" lists
the deleted items of the volume. Each deleted file with data must be in the
list with its long name, its size and the hash of its data, and the list must
have no other files. A name without long name records comes back with "_" for
its first letter. "dc_disc_image fat-files" must still give the live files.

Usage: fat_deleted_check.py DC_DISC_IMAGE WORK_FOLDER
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

# The names that mtools keeps without long name records: the delete writes over their first letter.
SHORT_ONLY = {"short.txt", "large.bin"}


def fnv1a(data: bytes) -> str:
    """Gives the FNV-1a 64-bit hash of data as 16 hexadecimal digits."""
    h = 0xCBF29CE484222325
    for b in data:
        h = ((h ^ b) * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
    return f"{h:016x}"


def make_tree(root: pathlib.Path, big: bool) -> None:
    """Makes the source tree. big adds a file of many clusters, which does not fit on a floppy."""
    rng = random.Random(2026)
    (root / "KEEP.TXT").write_bytes(b"This file stays\r\n")
    (root / "Holiday photo.jpg").write_bytes(b"\xff\xd8\xff\xe0" + rng.randbytes(9000))
    (root / "short.txt").write_bytes(rng.randbytes(300))
    (root / "Grüße äöü.txt").write_bytes(rng.randbytes(42))
    (root / "empty.bin").write_bytes(b"")
    old = root / "Old Folder"
    old.mkdir()
    for i in range(5):
        (old / f"old file {i}.dat").write_bytes(rng.randbytes(rng.randrange(1, 4000)))
    if big:
        (root / "large.bin").write_bytes(rng.randbytes(2_000_000))


def main() -> int:
    """Makes each volume, deletes files with mtools, and compares the deleted list with the deleted files."""
    if len(sys.argv) != 3:
        print(__doc__)
        return 2
    tool = sys.argv[1]
    work = pathlib.Path(sys.argv[2]).resolve()
    if work.exists():
        shutil.rmtree(work)
    work.mkdir(parents=True)
    env = dict(os.environ, MTOOLS_SKIP_CHECK="1", LC_ALL="C.UTF-8")
    failures = 0
    for fat, kib, extra in VOLUMES:
        src = work / f"src-{fat}"
        src.mkdir()
        big = fat != "FAT12"
        make_tree(src, big)
        image = work / f"{fat}.img"
        subprocess.run(["mkfs.fat", "-C", "-F", fat[3:], "-n", f"DUB {fat}", *extra, str(image), str(kib)],
                       check=True, capture_output=True)
        items = sorted(str(p) for p in src.iterdir())
        subprocess.run(["mcopy", "-s", "-Q", "-i", str(image), *items, "::/"], check=True, env=env)
        gone = ["Holiday photo.jpg", "short.txt", "Grüße äöü.txt", "empty.bin"] + (["large.bin"] if big else [])
        for name in gone:
            subprocess.run(["mdel", "-i", str(image), f"::/{name}"], check=True, env=env)
        subprocess.run(["mdeltree", "-i", str(image), "::/Old Folder"], check=True, env=env)
        expected = {"/Old Folder\td\tmedium"}
        for path in [src / n for n in gone] + sorted((src / "Old Folder").iterdir()):
            data = path.read_bytes()
            if data:
                rel = "/" + path.relative_to(src).as_posix()
                # mtools keeps a lowercase 8.3 name as a short name only, so its first letter is lost.
                if path.name in SHORT_ONLY:
                    rel = rel[: rel.rindex("/") + 1] + "_" + path.name[1:]
                expected.add(f"{rel}\tf\thigh\t{len(data)}\t{fnv1a(data)}")
        out = subprocess.run([tool, "fat-deleted", str(image)], capture_output=True, check=False)
        live = subprocess.run([tool, "fat-files", str(image)], capture_output=True, check=False)
        if out.returncode != 0 or live.returncode != 0:
            print(f"{fat}: dc_disc_image failed: {(out.stderr + live.stderr).decode(errors='replace')}")
            failures += 1
            continue
        got = set(out.stdout.decode("utf-8").splitlines())
        live_lines = live.stdout.decode("utf-8").splitlines()[1:]
        keep = f"/KEEP.TXT\tf\t17\t{fnv1a(b'This file stays' + bytes([13, 10]))}"
        if got != expected or live_lines != [keep]:
            failures += 1
            print(f"{fat}: DIFFERENT (live files {live_lines!r})")
            for line in sorted(expected - got):
                print(f"  missing: {line}")
            for line in sorted(got - expected):
                print(f"  extra:   {line}")
        else:
            print(f"{fat}: OK ({len(got)} deleted items)")
    print("All deleted-file lists agree" if failures == 0 else f"{failures} volumes differ")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
