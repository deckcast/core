#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Checks the HFS+ reader against hdiutil of macOS, which is a black box here.

hdiutil makes disk images of a source tree with HFS+ (journaled), with
case-sensitive HFS+ (HFSX), with no partition map, with a GPT and with an
Apple partition map. The tree has nested folders, names that are not ASCII,
an empty file, large files, a symbolic link and a hard link. "dc_disc_image
hfsplus-files" lists each image, and the list must be the same as the source
tree: the same paths, types, sizes and hashes. Names are compared in Unicode
form NFC, because HFS+ keeps them decomposed. Entries whose name starts with
"." in the root (for example .fseventsd) are the work of macOS and are left
out. The first line must give the kind of volume and the label.

Usage: hfsplus_check.py DC_DISC_IMAGE WORK_FOLDER
"""

import os
import pathlib
import random
import shutil
import subprocess
import sys
import unicodedata

IMAGES = [
    # (name, hdiutil -fs, hdiutil -layout, hdiutil -format, first field of the first line). UDRW is a raw image
    # without a UDIF trailer; UDRO and UDZO are UDIF images (uncompressed and zlib).
    ("plain", "HFS+", "NONE", "UDRW", "HFS+"),
    ("journaled-gpt", "Journaled HFS+", "GPTSPUD", "UDZO", "HFS+"),
    ("apple-map", "HFS+", "SPUD", "UDRO", "HFS+"),
    ("case-sensitive", "Case-sensitive Journaled HFS+", "GPTSPUD", "UDZO", "HFSX"),
]
LABEL = "DC HFS Test"


def fnv1a(data: bytes) -> str:
    """Gives the FNV-1a 64-bit hash of data as 16 hexadecimal digits."""
    h = 0xCBF29CE484222325
    for b in data:
        h = ((h ^ b) * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
    return f"{h:016x}"


def make_tree(root: pathlib.Path) -> None:
    """Makes the source tree."""
    rng = random.Random(1998)
    (root / "Read Me.txt").write_bytes(b"HFS+ test volume\n")
    (root / "Grüße äöü.txt").write_bytes(rng.randbytes(42))
    (root / "empty.bin").write_bytes(b"")
    (root / "large.bin").write_bytes(rng.randbytes(5_000_000))
    deep = root / "Folder One" / "Sub Folder" / "deeper"
    deep.mkdir(parents=True)
    (deep / "deep file.txt").write_bytes(rng.randbytes(5000))
    many = root / "Many"
    many.mkdir()
    for i in range(300):
        (many / f"file {i:03d}.dat").write_bytes(rng.randbytes(rng.randrange(0, 2000)))
    os.symlink("Read Me.txt", root / "link to read me")
    os.link(root / "Folder One" / "Sub Folder" / "deeper" / "deep file.txt", root / "hard link.txt")


def nfc(text: str) -> str:
    """Gives the NFC form of a text."""
    return unicodedata.normalize("NFC", text)


def tree_lines(root: pathlib.Path) -> set[str]:
    """Gives the lines that dc_disc_image writes for the source tree."""
    lines = set()
    for path in root.rglob("*"):
        rel = nfc("/" + path.relative_to(root).as_posix())
        if path.is_symlink():
            target = os.readlink(path).encode()
            lines.add(f"{rel}\tl\t{len(target)}\t{fnv1a(target)}")
        elif path.is_dir():
            lines.add(f"{rel}\td")
        else:
            data = path.read_bytes()
            lines.add(f"{rel}\tf\t{len(data)}\t{fnv1a(data)}")
    return lines


def main() -> int:
    """Makes each image with hdiutil, lists it with dc_disc_image and compares it with the source tree."""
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
    failures = 0
    for name, fs, layout, form, kind in IMAGES:
        image = work / f"{name}.dmg"
        subprocess.run(["hdiutil", "create", "-quiet", "-fs", fs, "-layout", layout, "-volname", LABEL, "-srcfolder",
                        str(src), "-format", form, "-ov", str(image)], check=True)
        out = subprocess.run([tool, "hfsplus-files", str(image)], capture_output=True, check=False)
        if out.returncode != 0:
            print(f"{name}: dc_disc_image failed: {out.stderr.decode(errors='replace')}")
            failures += 1
            continue
        lines = out.stdout.decode("utf-8").splitlines()
        head = f"{kind}\t{LABEL}"
        got = {nfc(line) for line in lines[1:] if not line.startswith("/.")}
        if lines[0] != head or got != expected:
            failures += 1
            print(f"{name}: DIFFERENT (first line {lines[0]!r}, expected {head!r})")
            for line in sorted(expected - got)[:20]:
                print(f"  missing: {line}")
            for line in sorted(got - expected)[:20]:
                print(f"  extra:   {line}")
        else:
            print(f"{name}: OK ({len(got)} entries)")
    print("All HFS+ images agree" if failures == 0 else f"{failures} images differ")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
