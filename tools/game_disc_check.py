#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Checks the readers of game discs against other programs, which are black boxes here.

- XDVDFS (Xbox and Xbox 360): "xdvdfs pack" writes a tree with 300 files in one folder and nested folders as an ISO
  file. "dc_disc_image game-files" must list the same tree with the same sizes and hashes.
- GameCube: the script writes a disc with the smallest system files that wit accepts. "dc_disc_image game-files" lists
  the disc and "wit extract" extracts it, and the two trees must be the same.

- Compressed images: "wit copy" writes the GameCube disc as CISO, GCZ, WBFS and WIA. "dc_image_pack unpack" must give
  the bytes of the disc again.
- Wii: "wit copy" makes an encrypted disc of the same files, and a WIA file of it. "dc_disc_image game-files" must list
  the same tree for both, and "wit verify" must accept the disc that "dc_image_pack unpack" makes of the WIA file.
- CHD: "chdman" makes files of a CD, a GD-ROM and a DVD with each codec. The tracks and the bytes must be the same as
  those of the source.

A program that is not on the PATH skips its check, and the script says so. With --require NAME the script fails when
the program is missing.

Usage: game_disc_check.py DC_DISC_IMAGE DC_IMAGE_PACK WORK_FOLDER [--require NAME]...
"""

import argparse
import math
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


class Tools:
    """The programs of core that the checks use."""

    def __init__(self, disc_image: str, image_pack: str) -> None:
        """Keeps the paths of dc_disc_image and dc_image_pack."""
        self.disc_image = disc_image
        self.image_pack = image_pack

    def tracks(self, image: pathlib.Path) -> str:
        """Gives the tracks of a disc image with the hashes of their data."""
        return run([self.disc_image, "tracks", str(image)])

    def unpack(self, image: pathlib.Path) -> pathlib.Path:
        """Writes the bytes of a compressed image next to it, and gives the new file."""
        out = image.with_name(image.name + ".out")
        run([self.image_pack, "unpack", str(image), str(out)])
        return out


def run(command: list[str]) -> str:
    """Runs a program and gives its output. A failure writes the errors of the program and stops the check."""
    done = subprocess.run(command, capture_output=True, text=True, errors="replace", timeout=300, check=False)
    if done.returncode != 0:
        raise SystemExit(f"{' '.join(command)}: exit code {done.returncode}\n{done.stderr[-2000:]}")
    return done.stdout


def list_image(tool: str, image: pathlib.Path, *keys: str) -> tuple[str, list[str]]:
    """Gives the first line and the sorted entries that dc_disc_image writes for an image, with an optional key file."""
    out = subprocess.run([tool, "game-files", str(image), *keys], check=True, capture_output=True, text=True).stdout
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


def check_xdvdfs(tools: Tools, work: pathlib.Path, tree: pathlib.Path) -> bool:
    """Packs the tree with xdvdfs and compares the list of the image with the tree."""
    image = work / "xbox.iso"
    subprocess.run(["xdvdfs", "pack", str(tree), str(image)], check=True, capture_output=True)
    first, got = list_image(tools.disc_image, image)
    return first.startswith("XDVDFS") and compare("XDVDFS", got, list_tree(tree))


def same_bytes(name: str, got: pathlib.Path, want: pathlib.Path) -> bool:
    """Tells if a file has the bytes of another one. More zeros at the end are permitted: some formats have only a
    fixed size."""
    a, b = got.read_bytes(), want.read_bytes()
    good = a[: len(b)] == b and not any(a[len(b) :])
    print(f"{name}: {'ok, the bytes are the same' if good else 'the bytes are not the same'}")
    return good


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


def check_gamecube(tools: Tools, work: pathlib.Path, tree: pathlib.Path) -> bool:
    """Compares the list of a GameCube disc with the files that wit extracts."""
    image, out = work / "gamecube.iso", work / "wit"
    make_gamecube(tree, image)
    subprocess.run(["wit", "extract", str(image), "--dest", str(out)], check=True, capture_output=True)
    first, got = list_image(tools.disc_image, image)
    # wit makes a folder for the partition, and adds its own text files (setup.txt), which are not on the disc.
    disc = next(path.parent for path in out.rglob("sys") if path.is_dir())
    want = [line for line in list_tree(disc) if line.startswith(("/sys", "/files"))]
    return first == "GameCube\tTest Disc" and compare("GameCube", got, want)


def check_containers(tools: Tools, work: pathlib.Path, _tree: pathlib.Path) -> bool:
    """Compares the GameCube disc with the disc in each format that wit writes."""
    image = work / "gamecube.iso"
    good = True
    for name, options in (
        ("disc.ciso", ["--ciso"]),
        ("disc.gcz", ["--gcz"]),
        ("disc.wbfs", ["--wbfs"]),
        ("none.wia", ["--wia", "--compression", "NONE"]),
        ("purge.wia", ["--wia", "--compression", "PURGE"]),
        ("bzip2.wia", ["--wia", "--compression", "BZIP2"]),
        ("lzma.wia", ["--wia", "--compression", "LZMA"]),
        ("lzma2.wia", ["--wia", "--compression", "LZMA2"]),
    ):
        packed = work / name
        run(["wit", "copy", str(image), str(packed), "--overwrite", *options])
        good = same_bytes(name, tools.unpack(packed), image) and good
    return good


def check_wii(tools: Tools, work: pathlib.Path, _tree: pathlib.Path) -> bool:
    """Makes an encrypted Wii disc of the files of the GameCube disc, and reads it with the key of its partition."""
    source = work / "wii"
    disc = next(path.parent for path in (work / "wit").rglob("sys") if path.is_dir())
    shutil.copytree(disc, source)
    boot = bytearray((source / "sys" / "boot.bin").read_bytes())
    boot[0:6] = b"RTSE99"
    struct.pack_into(">II", boot, 0x18, 0x5D1C9EA3, 0)
    (source / "sys" / "boot.bin").write_bytes(boot)
    image, packed, key = work / "wii.iso", work / "wii.wia", work / "wii.key"
    run(["wit", "copy", str(source), str(image), "--overwrite"])
    run(["wit", "copy", str(image), str(packed), "--overwrite", "--wia", "--compression", "LZMA2"])
    # A WIA file has the key of each partition in plain text. This disc is not a game: wit made it here.
    with packed.open("rb") as file:
        file.seek(0x48 + 0x98)
        file.seek(struct.unpack(">Q", file.read(8))[0])
        key.write_bytes(file.read(16))
    first, got = list_image(tools.disc_image, image, str(key))
    want = [line for line in list_tree(source) if line.startswith("/files/")]
    good = first.startswith("Wii") and compare("Wii", [x[5:] for x in got if x.startswith("/DATA/files/")], want)
    good = compare("Wii WIA", list_image(tools.disc_image, packed, str(key))[1], got) and good
    out = tools.unpack(packed)
    run(["wit", "verify", str(out)])
    print("Wii WIA: ok, wit accepts the hashes and the encryption")
    out.unlink()
    return good


def tone(sectors: int, step: float) -> bytes:
    """Gives stereo sound with a little noise, which FLAC compresses."""
    rng = random.Random(7)
    out = bytearray()
    for i in range(sectors * 588):
        value = int(12000 * math.sin(i * step))
        out += struct.pack("<hh", value, value // 2 + rng.randrange(-3, 4))
    return bytes(out)


def check_chd(tools: Tools, work: pathlib.Path, tree: pathlib.Path) -> bool:
    """Compares a CD, a GD-ROM and a DVD with the CHD files that chdman makes of them."""
    folder = work / "chd"
    folder.mkdir()
    make_gamecube(tree, folder / "source.iso")
    iso = (folder / "source.iso").read_bytes()[: 2048 * 600].ljust(2048 * 600, b"\0")
    (folder / "data.iso").write_bytes(iso)
    (folder / "one.bin").write_bytes(tone(300, 0.05) + random.Random(1).randbytes(2352 * 30) + bytes(2352 * 33))
    (folder / "two.bin").write_bytes(tone(201, 0.01))
    cooked = folder / "cooked.cue"
    cooked.write_text(
        'FILE "data.iso" BINARY\n  TRACK 01 MODE1/2048\n    INDEX 01 00:00:00\n'
        'FILE "one.bin" BINARY\n  TRACK 02 AUDIO\n    INDEX 00 00:00:00\n    INDEX 01 00:02:00\n'
        'FILE "two.bin" BINARY\n  TRACK 03 AUDIO\n    PREGAP 00:02:00\n    INDEX 01 00:00:00\n'
    )
    # The CloneCD file has the raw sectors with their parity. Track 2 starts at sector 600, and track 3 at 963.
    run([tools.disc_image, "convert", str(cooked), str(folder / "raw.ccd")])
    raw = folder / "raw.cue"
    raw.write_text(
        'FILE "raw.img" BINARY\n  TRACK 01 MODE1/2352\n    INDEX 01 00:00:00\n'
        "  TRACK 02 AUDIO\n    INDEX 00 00:08:00\n    INDEX 01 00:10:00\n"
        "  TRACK 03 AUDIO\n    INDEX 00 00:12:63\n    INDEX 01 00:14:63\n"
    )
    sectors = (folder / "raw.img").read_bytes()
    (folder / "g1.bin").write_bytes(sectors[: 2352 * 301])
    (folder / "g2.raw").write_bytes(sectors[2352 * 750 : 2352 * 950])
    (folder / "g3.bin").write_bytes(sectors[: 2352 * 600])
    gdrom = folder / "gdrom.gdi"
    gdrom.write_text("3\n1 0 4 2352 g1.bin 0\n2 451 0 2352 g2.raw 0\n3 45000 4 2352 g3.bin 0\n")

    good = True
    for source, codecs in ((cooked, ["cdzl"]), (raw, ["cdzl", "cdlz", "cdzs", "cdfl", "none"]), (gdrom, ["cdlz,cdfl"])):
        for codec in codecs:
            packed = folder / f"{source.stem}-{codec}.chd"
            run(["chdman", "createcd", "-i", str(source), "-o", str(packed), "-c", codec])
            same = tools.tracks(packed) == tools.tracks(source)
            print(f"{packed.name}: {'ok, the tracks are the same' if same else 'the tracks are not the same'}")
            good = same and good
    # The raw sectors of a CHD file have the parity again.
    run([tools.disc_image, "convert", str(folder / "raw-cdzl.chd"), str(folder / "again.ccd")])
    good = same_bytes("raw-cdzl.chd sectors", folder / "again.img", folder / "raw.img") and good

    dvd = folder / "dvd.iso"
    dvd.write_bytes((iso + (folder / "one.bin").read_bytes()).ljust(2048 * 1100, b"\0"))
    for codec in ("zlib", "lzma", "huff", "flac", "zstd", "none"):
        packed = folder / f"dvd-{codec}.chd"
        run(["chdman", "createdvd", "-i", str(dvd), "-o", str(packed), "-c", codec])
        good = same_bytes(packed.name, tools.unpack(packed), dvd) and good
    return good


def main() -> int:
    """Runs the checks of the programs that are on the PATH."""
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("disc_image")
    parser.add_argument("image_pack")
    parser.add_argument("work", type=pathlib.Path)
    parser.add_argument("--require", action="append", default=[])
    args = parser.parse_args()
    tools = Tools(args.disc_image, args.image_pack)
    tree = args.work / "tree"
    make_tree(tree)
    good = True
    # The later checks use the GameCube disc of the check before them.
    checks = (
        ("xdvdfs", check_xdvdfs),
        ("wit", check_gamecube),
        ("wit", check_containers),
        ("wit", check_wii),
        ("chdman", check_chd),
    )
    for program, check in checks:
        if shutil.which(program):
            good = check(tools, args.work, tree) and good
        else:
            print(f"{program} is not on the PATH: its check did not run")
            good = good and program not in args.require
    return 0 if good else 1


if __name__ == "__main__":
    sys.exit(main())
