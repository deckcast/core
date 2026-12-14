#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Checks the archive reader against 7-Zip and the tarfile module, which are black boxes here.

7-Zip (7z) writes a source tree as 7z archives (LZMA2 solid, PPMd, BZip2 and
not solid), as ZIP archives (Deflate, BZip2 and LZMA), as TAR
archives in gzip, bzip2 and xz, and as one gzip and xz file. The tarfile
module of Python writes TAR archives with symbolic links and hard links.
"dc_disc_image archive-files" lists each archive, and the list must be the same
as the source tree: the same paths, types, sizes and hashes. Its first line
must give the format.

Usage: archive_check.py DC_DISC_IMAGE WORK_FOLDER
"""

import pathlib
import random
import shutil
import subprocess
import sys
import tarfile

# (name, format of the first line, 7z commands): each command is the arguments of "7z a" after the archive name.
SEVEN_ZIP = [
    ("lzma2.7z", "7z", [["-t7z", "-m0=LZMA2", "-ms=on"]]),
    ("ppmd.7z", "7z", [["-t7z", "-m0=PPMd", "-ms=on"]]),
    ("bzip2.7z", "7z", [["-t7z", "-m0=BZip2", "-ms=off"]]),
    ("deflate.zip", "ZIP", [["-tzip", "-mm=Deflate"]]),
    ("bzip2.zip", "ZIP", [["-tzip", "-mm=BZip2"]]),
    ("lzma.zip", "ZIP", [["-tzip", "-mm=LZMA"]]),
    ("plain.tar", "TAR", [["-ttar"]]),
]
# TAR archives in a compressed file: (name, 7z type of the outer file, filter name).
COMPRESSED_TAR = [("plain.tar.gz", "gzip", "gzip"), ("plain.tar.bz2", "bzip2", "bzip2"), ("plain.tar.xz", "xz", "xz")]


def fnv1a(data: bytes) -> str:
    """Gives the FNV-1a 64-bit hash of data as 16 hexadecimal digits."""
    h = 0xCBF29CE484222325
    for b in data:
        h = ((h ^ b) * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
    return f"{h:016x}"


def make_tree(root: pathlib.Path) -> None:
    """Makes the source tree: nested folders, names that are not ASCII, an empty file and large files."""
    rng = random.Random(1999)
    (root / "readme.txt").write_bytes(b"Archive test\n" * 50)
    (root / "Grüße äöü.txt").write_bytes(rng.randbytes(42))
    (root / "empty.bin").write_bytes(b"")
    (root / "large.bin").write_bytes(bytes(rng.randrange(16) for _ in range(2_000_000)))
    deep = root / "Folder One" / "Sub Folder" / "deeper"
    deep.mkdir(parents=True)
    (deep / "deep file.txt").write_bytes(rng.randbytes(5000))
    many = root / "many"
    many.mkdir()
    for i in range(100):
        (many / f"file {i:03d}.dat").write_bytes(rng.randbytes(rng.randrange(0, 3000)))


def tree_lines(root: pathlib.Path) -> set[str]:
    """Gives the lines that dc_disc_image writes for the source tree."""
    lines = set()
    for path in root.rglob("*"):
        rel = "/" + path.relative_to(root).as_posix()
        if path.is_symlink():
            target = str(path.readlink()).encode()
            lines.add(f"{rel}\tl\t{len(target)}\t{fnv1a(target)}")
        elif path.is_dir():
            lines.add(f"{rel}\td")
        else:
            data = path.read_bytes()
            lines.add(f"{rel}\tf\t{len(data)}\t{fnv1a(data)}")
    return lines


def check(tool: str, archive: pathlib.Path, head: str, expected: set[str]) -> bool:
    """Lists an archive with dc_disc_image and compares the list with the expected lines."""
    out = subprocess.run([tool, "archive-files", str(archive)], capture_output=True, check=False)
    if out.returncode != 0:
        print(f"{archive.name}: dc_disc_image failed: {out.stderr.decode(errors='replace')}")
        return False
    lines = out.stdout.decode("utf-8").splitlines()
    got = set(lines[1:])
    if not lines[0].startswith(head) or got != expected:
        print(f"{archive.name}: DIFFERENT (first line {lines[0]!r}, expected {head!r})")
        for line in sorted(expected - got)[:20]:
            print(f"  missing: {line}")
        for line in sorted(got - expected)[:20]:
            print(f"  extra:   {line}")
        return False
    print(f"{archive.name}: OK ({len(got)} entries)")
    return True


def main() -> int:
    """Writes each archive, lists it with dc_disc_image and compares it with the source tree."""
    if len(sys.argv) != 3:
        print(__doc__)
        return 2
    tool = sys.argv[1]
    work = pathlib.Path(sys.argv[2])
    if work.exists():
        shutil.rmtree(work)
    src = work / "src"
    src.mkdir(parents=True)
    make_tree(src)
    expected = tree_lines(src)
    items = sorted(p.name for p in src.iterdir())
    failures = 0
    for name, head, commands in SEVEN_ZIP:
        archive = work / name
        for args in commands:
            subprocess.run(["7z", "a", str(archive), *args, *items], cwd=src, check=True, capture_output=True)
        failures += 0 if check(tool, archive, head, expected) else 1
    for name, kind, flt in COMPRESSED_TAR:
        archive = work / name
        subprocess.run(["7z", "a", f"-t{kind}", str(archive), str(work / "plain.tar")], check=True,
                       capture_output=True)
        failures += 0 if check(tool, archive, f"TAR\t{flt}", expected) else 1
    # One compressed file with no archive: one entry with the name of the file without the extension.
    one = work / "large.bin"
    shutil.copyfile(src / "large.bin", one)
    data = one.read_bytes()
    for ext, kind in (("gz", "gzip"), ("xz", "xz")):
        archive = work / f"large.bin.{ext}"
        subprocess.run(["7z", "a", f"-t{kind}", str(archive), str(one)], check=True, capture_output=True)
        failures += 0 if check(tool, archive, "Compressed file", {f"/large.bin\tf\t{len(data)}\t{fnv1a(data)}"}) else 1
    # Links: the tarfile module writes a symbolic link and a hard link.
    (src / "link to readme").symlink_to("readme.txt")
    linked = work / "links.tar"
    with tarfile.open(linked, "w", format=tarfile.PAX_FORMAT) as tar:
        for path in sorted(src.rglob("*")):
            tar.add(path, arcname=path.relative_to(src).as_posix(), recursive=False)
        hard = tarfile.TarInfo("hard link to large.bin")
        hard.type = tarfile.LNKTYPE
        hard.linkname = "large.bin"
        tar.addfile(hard)
    big = (src / "large.bin").read_bytes()
    with_links = tree_lines(src) | {f"/hard link to large.bin\tf\t{len(big)}\t{fnv1a(big)}"}
    failures += 0 if check(tool, linked, "TAR", with_links) else 1
    print("All archives agree" if failures == 0 else f"{failures} archives differ")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
