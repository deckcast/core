#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Checks the Rock Ridge reader against genisoimage, which is a black box here.

The script makes a source tree with a folder deeper than 8 levels (genisoimage
moves it to "rr_moved" and links it back with CL and PL entries), symbolic
links, long names with spaces and mixed case, and files of different sizes.
genisoimage writes the tree as an ISO file with Rock Ridge and Joliet.
"dc_disc_image files" lists the ISO file, and the list must be the same as the
source tree: the same paths, types, sizes and hashes. The empty "rr_moved"
folder that genisoimage leaves in the root is not part of the source tree.

Usage: rock_ridge_check.py DC_DISC_IMAGE WORK_FOLDER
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
    """Makes the source tree: deep folders, links, long names and files."""
    rng = random.Random(1282)
    deep = root / "a" / "b" / "c" / "d" / "e" / "f" / "g" / "h" / "i" / "j" / "k"
    deep.mkdir(parents=True)
    (deep / "deep.txt").write_bytes(b"deep\n")
    (root / "a" / "b" / "c" / "d" / "e" / "f" / "g" / "h" / "i" / "beside.bin").write_bytes(rng.randbytes(5000))
    long_folder = root / "A Long Mixed-Case Folder Name With Spaces"
    long_folder.mkdir()
    (long_folder / "Data File Number One.bin").write_bytes(rng.randbytes(300000))
    (long_folder / "empty").write_bytes(b"")
    (long_folder / ("n" * 120 + ".txt")).write_bytes(b"a long name\n")
    (root / "small.txt").write_bytes(b"hello\n")
    os.symlink("a/b/c", root / "link-to-c")
    os.symlink("/etc/hosts", root / "absolute")
    os.symlink("../../..", root / "a" / "b" / "up")
    os.symlink("./x/../y//z", root / "a" / "odd")
    os.symlink("A Long Mixed-Case Folder Name With Spaces/" + "n" * 120 + ".txt", root / "long-link")


def list_tree(root: pathlib.Path) -> list[str]:
    """Lists the source tree in the format of "dc_disc_image files"."""
    lines = []
    for folder, folders, files in os.walk(root):
        for name in folders + files:
            path = pathlib.Path(folder) / name
            rel = "/" + path.relative_to(root).as_posix()
            if path.is_symlink():
                target = os.readlink(path).encode()
                lines.append(f"{rel}\tl\t{len(target)}\t{fnv1a(target)}")
            elif path.is_dir():
                lines.append(f"{rel}\td")
            else:
                data = path.read_bytes()
                lines.append(f"{rel}\tf\t{len(data)}\t{fnv1a(data)}")
    return sorted(lines)


def main() -> int:
    """Makes the tree and the ISO file, and compares the two lists."""
    tool, work = sys.argv[1], pathlib.Path(sys.argv[2])
    src = work / "src"
    src.mkdir(parents=True)
    make_tree(src)
    iso = work / "rr.iso"
    subprocess.run(["genisoimage", "-quiet", "-R", "-J", "-joliet-long", "-o", str(iso), str(src)], check=True)
    listed = subprocess.run([tool, "files", str(iso)], check=True, capture_output=True, text=True).stdout
    got = sorted(line for line in listed.splitlines() if line != "/rr_moved\td")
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
