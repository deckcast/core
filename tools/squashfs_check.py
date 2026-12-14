#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Checks the SquashFS reader against mksquashfs (squashfs-tools), a black box here.

mksquashfs makes images of one source tree with each compressor (gzip, LZO,
LZ4, xz and zstd) and with other settings: the smallest and the largest block
size, no fragments, fragments for all files, and no compression at all. The
tree has nested folders, names that are not ASCII, an empty file, files of an
exact number of blocks, files of many blocks, a sparse file, symbolic links and
a named pipe. "dc_disc_image archive-files" lists each image, and the list must
be the same as the source tree: the same paths, types, sizes and hashes. Its
first line must give "SquashFS" and the compressor.

A compressor that the mksquashfs of the system does not have is skipped with a
note.

Usage: squashfs_check.py DC_DISC_IMAGE WORK_FOLDER
"""

import os
import pathlib
import random
import shutil
import subprocess
import sys

# (name, mksquashfs arguments, name of the compressor in the first line)
IMAGES = [
    ("gzip", ["-comp", "gzip"], "gzip"),
    ("lzo", ["-comp", "lzo"], "LZO"),
    ("lz4", ["-comp", "lz4", "-Xhc"], "LZ4"),
    ("xz", ["-comp", "xz"], "xz"),
    ("zstd", ["-comp", "zstd"], "zstd"),
    ("small-blocks", ["-comp", "gzip", "-b", "4096"], "gzip"),
    ("large-blocks", ["-comp", "xz", "-b", "1M"], "xz"),
    ("no-fragments", ["-comp", "gzip", "-no-fragments"], "gzip"),
    ("all-fragments", ["-comp", "zstd", "-always-use-fragments"], "zstd"),
    ("stored", ["-comp", "gzip", "-noI", "-noD", "-noF", "-noX"], "gzip"),
]


def fnv1a(data: bytes) -> str:
    """Gives the FNV-1a 64-bit hash of data as 16 hexadecimal digits."""
    h = 0xCBF29CE484222325
    for b in data:
        h = ((h ^ b) * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
    return f"{h:016x}"


def make_tree(root: pathlib.Path) -> None:
    """Makes the source tree."""
    rng = random.Random(2009)
    (root / "README").write_bytes(b"SquashFS test image\n")
    (root / "Grüße äöü.txt").write_bytes(rng.randbytes(42))
    (root / "empty").write_bytes(b"")
    (root / "one block").write_bytes(rng.randbytes(131072))
    (root / "two blocks and a tail").write_bytes(bytes(rng.randrange(0, 8) for _ in range(2 * 131072 + 777)))
    (root / "large.bin").write_bytes(rng.randbytes(3_000_000))
    with open(root / "sparse.img", "wb") as f:
        f.write(b"start")
        f.seek(5_000_000)
        f.write(b"end")
    deep = root / "Folder One" / "Sub Folder" / "deeper"
    deep.mkdir(parents=True)
    (deep / "deep file.txt").write_bytes(b"deep\n" * 1000)
    many = root / "many"
    many.mkdir()
    for i in range(700):
        (many / f"file number {i:04d}.dat").write_bytes(rng.randbytes(rng.randrange(0, 3000)))
    (root / "empty folder").mkdir()
    os.symlink("Folder One/Sub Folder", root / "link to folder")
    os.symlink("README", root / "Folder One" / "link")
    os.mkfifo(root / "pipe")


def tree_lines(root: pathlib.Path) -> set[str]:
    """Gives the lines that dc_disc_image writes for the source tree."""
    lines = set()
    for path in sorted(root.rglob("*")):
        rel = "/" + path.relative_to(root).as_posix()
        if path.is_symlink():
            target = os.readlink(path).encode()
            lines.add(f"{rel}\tl\t{len(target)}\t{fnv1a(target)}")
        elif path.is_dir():
            lines.add(f"{rel}\td")
        elif path.is_fifo():
            lines.add(f"{rel}\tf\t0\t{fnv1a(b'')}")
        else:
            data = path.read_bytes()
            lines.add(f"{rel}\tf\t{len(data)}\t{fnv1a(data)}")
    return lines


def main() -> int:
    """Makes each image, lists it with dc_disc_image and compares it with the source tree."""
    if len(sys.argv) != 3:
        print(__doc__)
        return 2
    tool = sys.argv[1]
    work = pathlib.Path(sys.argv[2])
    shutil.rmtree(work, ignore_errors=True)
    src = work / "src"
    src.mkdir(parents=True)
    make_tree(src)
    expected = tree_lines(src)
    ok = True
    for name, args, form in IMAGES:
        image = work / f"{name}.sqfs"
        made = subprocess.run(["mksquashfs", str(src), str(image), "-noappend", "-quiet", "-no-progress", *args],
                              capture_output=True, check=False)
        if made.returncode != 0:
            text = made.stderr.decode(errors="replace").strip()
            if "not supported" in text or "Unrecognised compressor" in text or "Unrecognized compressor" in text:
                print(f"{name}: SKIPPED, mksquashfs has no such compressor ({text.splitlines()[0]})")
                continue
            print(f"{name}: mksquashfs failed: {text}")
            ok = False
            continue
        out = subprocess.run([tool, "archive-files", str(image)], capture_output=True, check=False)
        if out.returncode != 0:
            print(f"{name}: dc_disc_image failed: {out.stderr.decode(errors='replace').strip()}")
            ok = False
            continue
        lines = [line for line in out.stdout.decode("utf-8").split("\n") if line]
        got = set(lines[1:])
        head = f"SquashFS\t{form}"
        if lines[0] != head or got != expected:
            print(f"{name}: DIFFERENT (first line {lines[0]!r}, expected {head!r})")
            for line in sorted(expected - got)[:20]:
                print(f"  missing: {line}")
            for line in sorted(got - expected)[:20]:
                print(f"  extra:   {line}")
            ok = False
            continue
        print(f"{name}: OK ({len(got)} entries)")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
