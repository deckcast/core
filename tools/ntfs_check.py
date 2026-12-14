#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Checks the NTFS reader against mkntfs and ntfscp (ntfs-3g), which are black boxes here.

For clusters of 512, 4096 and 65536 bytes, mkntfs makes an empty volume with a
label, and ntfscp copies files into its root folder: small files (in their
MFT records), large files (in runs), names with letters that are not ASCII and
enough files that the root index has INDX blocks. One more volume has
compression on (mkntfs -C), so that ntfscp can write compressed files.
"dc_disc_image ntfs-files" lists each volume, and the list must be the same as
the source files: the same paths, sizes and hashes. Its first line must give
"NTFS 3.1" and the label.

Usage: ntfs_check.py DC_DISC_IMAGE WORK_FOLDER
"""

import pathlib
import random
import shutil
import subprocess
import sys

VOLUMES = [
    # (name, mkntfs cluster size, extra mkntfs arguments)
    ("c512", 512, []),
    ("c4096", 4096, []),
    ("c65536", 65536, []),
    ("compressed", 4096, ["-C"]),
]

VOLUME_BYTES = 128 << 20


def fnv1a(data: bytes) -> str:
    """Gives the FNV-1a 64-bit hash of data as 16 hexadecimal digits."""
    h = 0xCBF29CE484222325
    for b in data:
        h = ((h ^ b) * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
    return f"{h:016x}"


def make_files(root: pathlib.Path) -> None:
    """Makes the source files: text that compresses, random bytes, and many small files."""
    rng = random.Random(1993)
    text = b"".join(b"Line %d of a text file that NTFS can compress well.\r\n" % i for i in range(40000))
    (root / "readme.txt").write_bytes(b"NTFS test volume\r\n")
    (root / "text.txt").write_bytes(text)
    (root / "random.bin").write_bytes(rng.randbytes(2_500_000))
    (root / "Grüße äöü €.txt").write_bytes(rng.randbytes(4321))
    (root / "empty.bin").write_bytes(b"")
    for i in range(300):
        (root / f"file number {i:03d}.dat").write_bytes(rng.randbytes(rng.randrange(0, 3000)))


def file_lines(root: pathlib.Path) -> set[str]:
    """Gives the lines that dc_disc_image writes for the source files."""
    lines = set()
    for path in root.iterdir():
        data = path.read_bytes()
        lines.add(f"/{path.name}\tf\t{len(data)}\t{fnv1a(data)}")
    return lines


def main() -> int:
    """Makes each volume, lists it with dc_disc_image and compares it with the source files."""
    if len(sys.argv) != 3:
        print(__doc__)
        return 2
    tool = sys.argv[1]
    work = pathlib.Path(sys.argv[2])
    if work.exists():
        shutil.rmtree(work)
    work.mkdir(parents=True)
    src = work / "src"
    src.mkdir()
    make_files(src)
    expected = file_lines(src)
    failures = 0
    for name, cluster, extra in VOLUMES:
        image = work / f"{name}.img"
        with open(image, "wb") as f:
            f.truncate(VOLUME_BYTES)
        label = f"Dub {name}"
        subprocess.run(["mkntfs", "-F", "-Q", "-q", "-c", str(cluster), "-L", label, *extra, str(image)],
                       check=True, capture_output=True)
        for path in sorted(src.iterdir()):
            subprocess.run(["ntfscp", "-q", str(image), str(path), "/" + path.name], check=True, capture_output=True)
        out = subprocess.run([tool, "ntfs-files", str(image)], capture_output=True, check=False)
        if out.returncode != 0:
            print(f"{name}: dc_disc_image failed: {out.stderr.decode(errors='replace')}")
            failures += 1
            continue
        lines = out.stdout.decode("utf-8").splitlines()
        head = f"NTFS 3.1\t{label}"
        got = set(lines[1:])
        if lines[0] != head or got != expected:
            failures += 1
            print(f"{name}: DIFFERENT (first line {lines[0]!r}, expected {head!r})")
            for line in sorted(expected - got)[:20]:
                print(f"  missing: {line}")
            for line in sorted(got - expected)[:20]:
                print(f"  extra:   {line}")
        else:
            print(f"{name}: OK ({len(got)} entries)")
    print("All NTFS volumes agree" if failures == 0 else f"{failures} volumes differ")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
