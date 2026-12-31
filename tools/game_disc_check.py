#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Checks the readers of game discs against other programs, which are black boxes here.

- XDVDFS (Xbox and Xbox 360): "xdvdfs pack" writes a tree with 300 files in one folder and nested folders as an ISO
  file. "dc_disc_image game-files" must list the same tree with the same sizes and hashes.
- GameCube: the script writes a disc with the smallest system files that wit accepts. "dc_disc_image game-files" lists
  the disc and "wit extract" extracts it, and the two trees must be the same.

A program that is not on the PATH skips its check, and the script says so. With --require NAME the script fails when
the program is missing.

Usage: game_disc_check.py DC_DISC_IMAGE WORK_FOLDER [--require NAME]...
"""

import argparse
import os
import pathlib
import random
import shutil
import struct
import subprocess
import sys


def fnv1a(data: bytes) -> str:
    """Gives the FNV-1a 64-bit hash of data as 16 hexadecimal digits."""
    h = 0xCBF29CE484222325
    for b in data:
        h = ((h ^ b) * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
    return f"{h:016x}"


def make_tree(root: pathlib.Path) -> None:
    """Makes the source tree: a folder with many files, nested folders, and files of different sizes."""
    rng = random.Random(2001)
    many = root / "Many"
    many.mkdir(parents=True)
    for i in range(300):
        (many / f"file {i:03d}.dat").write_bytes(rng.randbytes(rng.randrange(1, 5000)))
    deep = root / "Media" / "Art" / "Menu"
    deep.mkdir(parents=True)
    (deep / "logo.bin").write_bytes(rng.randbytes(300000))
    (deep / "sector.bin").write_bytes(rng.randbytes(2048))
    (root / "Media" / "notes.txt").write_bytes(b"notes\n")
    (root / "default.xex").write_bytes(rng.randbytes(70000))


def list_tree(root: pathlib.Path) -> list[str]:
    """Lists a folder of the computer in the format of "dc_disc_image game-files"."""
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


def list_image(tool: str, image: pathlib.Path) -> tuple[str, list[str]]:
    """Gives the first line and the sorted entries that dc_disc_image writes for an image."""
    out = subprocess.run([tool, "game-files", str(image)], check=True, capture_output=True, text=True).stdout
    lines = out.splitlines()
    return lines[0], sorted(lines[1:])


def compare(name: str, got: list[str], want: list[str]) -> bool:
    """Writes the differences of two lists, and tells if the lists are the same."""
    for line in sorted(set(want) - set(got)):
        print(f"{name}: missing: {line}")
    for line in sorted(set(got) - set(want)):
        print(f"{name}: extra:   {line}")
    if got == want:
        print(f"{name}: ok, {len(got)} entries are the same")
    return got == want


def check_xdvdfs(tool: str, work: pathlib.Path, tree: pathlib.Path) -> bool:
    """Packs the tree with xdvdfs and compares the list of the image with the tree."""
    image = work / "xbox.iso"
    subprocess.run(["xdvdfs", "pack", str(tree), str(image)], check=True, capture_output=True)
    first, got = list_image(tool, image)
    return first.startswith("XDVDFS") and compare("XDVDFS", got, list_tree(tree))


def make_gamecube(tree: pathlib.Path, image: pathlib.Path) -> None:
    """Writes a GameCube disc with the files of a tree: a header, an empty apploader, a small program and the table."""
    rows: list[tuple[pathlib.Path, int, int]] = []

    def add(folder: pathlib.Path, parent: int) -> int:
        """Adds a folder and its contents to the rows, and gives the row after them."""
        number = len(rows)
        rows.append((folder, parent, 0))
        for path in sorted(folder.iterdir(), key=lambda p: p.name.lower()):
            if path.is_dir():
                add(path, number)
            else:
                rows.append((path, 0, 0))
        rows[number] = (folder, parent, len(rows))
        return len(rows)

    add(tree, 0)
    names = bytearray()
    dol_at, fst_at = 0x3000, 0x4000
    table_bytes = len(rows) * 12 + sum(len(p.name.encode()) + 1 for p, _, _ in rows[1:])
    at = (fst_at + table_bytes + 0x7FFF) // 0x8000 * 0x8000
    table = bytearray()
    data = bytearray()
    start = at
    for i, (path, parent, after) in enumerate(rows):
        name = 0 if i == 0 else len(names)
        if i > 0:
            names += path.name.encode() + b"\0"
        if path.is_dir():
            table += struct.pack(">III", 0x01000000 | name, parent, after)
            continue
        contents = path.read_bytes()
        table += struct.pack(">III", name, start + len(data), len(contents))
        data += contents + bytes(-len(contents) % 32)
    disc = bytearray(at)
    disc[0:8] = b"GTSE99\0\1"
    struct.pack_into(">I", disc, 0x1C, 0xC2339F3D)
    disc[0x20:0x29] = b"Test Disc"
    struct.pack_into(">IIII", disc, 0x420, dol_at, fst_at, table_bytes, table_bytes)
    disc[0x2440:0x244A] = b"2026/12/31"
    struct.pack_into(">III", disc, 0x2450, 0x81200000, 0x40, 0x20)
    # The program has one text section of 64 bytes that starts at byte 256.
    struct.pack_into(">I", disc, dol_at, 0x100)
    struct.pack_into(">I", disc, dol_at + 0x48, 0x80003100)
    struct.pack_into(">I", disc, dol_at + 0x90, 0x40)
    struct.pack_into(">I", disc, dol_at + 0xE0, 0x80003100)
    disc[fst_at : fst_at + table_bytes] = table + names
    image.write_bytes(bytes(disc) + bytes(data) + bytes(-len(data) % 0x8000))


def check_gamecube(tool: str, work: pathlib.Path, tree: pathlib.Path) -> bool:
    """Compares the list of a GameCube disc with the files that wit extracts."""
    image, out = work / "gamecube.iso", work / "wit"
    make_gamecube(tree, image)
    subprocess.run(["wit", "extract", str(image), "--dest", str(out)], check=True, capture_output=True)
    first, got = list_image(tool, image)
    # wit makes a folder for the partition, and adds its own text files (setup.txt), which are not on the disc.
    disc = next(path.parent for path in out.rglob("sys") if path.is_dir())
    want = [line for line in list_tree(disc) if line.startswith(("/sys", "/files"))]
    return first == "GameCube\tTest Disc" and compare("GameCube", got, want)


def main() -> int:
    """Runs the checks of the programs that are on the PATH."""
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("tool")
    parser.add_argument("work", type=pathlib.Path)
    parser.add_argument("--require", action="append", default=[])
    args = parser.parse_args()
    tree = args.work / "tree"
    make_tree(tree)
    good = True
    for program, check in (("xdvdfs", check_xdvdfs), ("wit", check_gamecube)):
        if shutil.which(program):
            good = check(args.tool, args.work, tree) and good
        else:
            print(f"{program} is not on the PATH: its check did not run")
            good = good and program not in args.require
    return 0 if good else 1


if __name__ == "__main__":
    sys.exit(main())
