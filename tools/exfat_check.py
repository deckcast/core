#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Checks the exFAT reader against mkfs.exfat and the exFAT driver of Linux, which are black boxes here.

For clusters of 4 KiB and 32 KiB, mkfs.exfat (exfatprogs) makes an empty
volume with a label. The volume is mounted with the exFAT driver of the Linux
kernel (this needs sudo), and a source tree is copied into it: long names,
names with letters that are not ASCII, nested folders, a folder with many
files, an empty file, and two large files that are written in turns, so that
their clusters are not one after the other and the driver keeps them in FAT
chains. "dc_disc_image exfat-files" lists the volume after the unmount, and the
list must be the same as the source tree: the same paths, types, sizes and
hashes. Its first line must give "exFAT" and the label.

Usage: exfat_check.py DC_DISC_IMAGE WORK_FOLDER
"""

import os
import pathlib
import random
import shutil
import subprocess
import sys

VOLUMES = [
    # (name, mkfs.exfat cluster size)
    ("c4k", "4K"),
    ("c32k", "32K"),
]

VOLUME_BYTES = 96 << 20


def fnv1a(data: bytes) -> str:
    """Gives the FNV-1a 64-bit hash of data as 16 hexadecimal digits."""
    h = 0xCBF29CE484222325
    for b in data:
        h = ((h ^ b) * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
    return f"{h:016x}"


def make_tree(root: pathlib.Path) -> None:
    """Makes the source tree, without the two large files that are written in turns."""
    rng = random.Random(2006)
    (root / "README.TXT").write_bytes(b"exFAT test volume\r\n")
    (root / "A long file name with spaces and more than fifteen letters.data").write_bytes(rng.randbytes(3000))
    (root / "Grüße äöü €.txt").write_bytes(rng.randbytes(42))
    (root / "empty.bin").write_bytes(b"")
    deep = root / "DCIM" / "100CANON" / "Deeper"
    deep.mkdir(parents=True)
    (deep / "IMG_0001.JPG").write_bytes(rng.randbytes(70000))
    many = root / "Many"
    many.mkdir()
    for i in range(250):
        (many / f"file number {i:03d}.dat").write_bytes(rng.randbytes(rng.randrange(0, 900)))


def write_in_turns(folder: pathlib.Path, rng: random.Random) -> dict[str, bytes]:
    """Writes two files of 3 MB in parts of 64 KiB in turns, and gives their names and data."""
    files = {"interleaved one.bin": rng.randbytes(3_000_000), "interleaved two.bin": rng.randbytes(3_000_000)}
    handles = {name: open(folder / name, "wb") for name in files}
    try:
        for at in range(0, 3_000_000, 65536):
            for name, data in files.items():
                handles[name].write(data[at:at + 65536])
                handles[name].flush()
                os.fsync(handles[name].fileno())
    finally:
        for h in handles.values():
            h.close()
    return files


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
    """Makes each volume, fills it through the kernel driver, lists it with dc_disc_image and compares."""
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
    make_tree(src)
    big = write_in_turns(src, random.Random(7))
    failures = 0
    for name, cluster in VOLUMES:
        image = work / f"{name}.img"
        with open(image, "wb") as f:
            f.truncate(VOLUME_BYTES)
        label = f"Dub {name}"
        subprocess.run(["mkfs.exfat", "-c", cluster, "-L", label, str(image)], check=True, capture_output=True)
        mount = work / f"mnt-{name}"
        mount.mkdir()
        ids = f"uid={os.getuid()},gid={os.getgid()}"
        subprocess.run(["sudo", "mount", "-t", "exfat", "-o", f"loop,{ids}", str(image), str(mount)], check=True)
        try:
            for item in sorted(src.iterdir()):
                if item.name in big:
                    continue
                if item.is_dir():
                    shutil.copytree(item, mount / item.name)
                else:
                    shutil.copyfile(item, mount / item.name)
            written = write_in_turns(mount, random.Random(7))
            assert written == big
        finally:
            subprocess.run(["sudo", "umount", str(mount)], check=True)
        out = subprocess.run([tool, "exfat-files", str(image)], capture_output=True, check=False)
        if out.returncode != 0:
            print(f"{name}: dc_disc_image failed: {out.stderr.decode(errors='replace')}")
            failures += 1
            continue
        lines = out.stdout.decode("utf-8").splitlines()
        head = f"exFAT\t{label}"
        got = set(lines[1:])
        expected = tree_lines(src)
        if lines[0] != head or got != expected:
            failures += 1
            print(f"{name}: DIFFERENT (first line {lines[0]!r}, expected {head!r})")
            for line in sorted(expected - got)[:20]:
                print(f"  missing: {line}")
            for line in sorted(got - expected)[:20]:
                print(f"  extra:   {line}")
        else:
            print(f"{name}: OK ({len(got)} entries)")
    print("All exFAT volumes agree" if failures == 0 else f"{failures} volumes differ")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
