#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Checks the deleted-file scan of the exFAT reader against the exFAT driver of Linux, which is a black box here.

For clusters of 4 KiB and 32 KiB, mkfs.exfat (exfatprogs) makes an empty
volume. The volume is mounted with the exFAT driver of the Linux kernel (this
needs sudo). The script copies files into it, writes two large files in turns
(so that the driver keeps them in FAT chains), and then deletes some files, one
of the large files and a folder with its files. "dc_disc_image exfat-deleted"
lists the deleted items after the unmount. Each deleted file with data must be
in the list with its name, its size and the hash of its data, with a
confidence that is not low, and the list must have no other files. The deleted
folder must be in the list. "dc_disc_image exfat-files" must still give the
live files.

Usage: exfat_deleted_check.py DC_DISC_IMAGE WORK_FOLDER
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

VOLUME_BYTES = 64 << 20


def fnv1a(data: bytes) -> str:
    """Gives the FNV-1a 64-bit hash of data as 16 hexadecimal digits."""
    h = 0xCBF29CE484222325
    for b in data:
        h = ((h ^ b) * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
    return f"{h:016x}"


def make_tree(root: pathlib.Path) -> None:
    """Makes the source tree: files to keep, files to delete and a folder to delete."""
    rng = random.Random(2026)
    (root / "keep.txt").write_bytes(b"This file stays\r\n")
    (root / "Holiday photo.jpg").write_bytes(b"\xff\xd8\xff\xe0" + rng.randbytes(90000))
    (root / "A long file name with spaces and more than fifteen letters.data").write_bytes(rng.randbytes(3000))
    (root / "Grüße äöü €.txt").write_bytes(rng.randbytes(42))
    (root / "empty.bin").write_bytes(b"")
    old = root / "Old Folder"
    old.mkdir()
    for i in range(40):
        (old / f"old file {i:02d}.dat").write_bytes(rng.randbytes(rng.randrange(1, 9000)))


def write_in_turns(folder: pathlib.Path) -> dict[str, bytes]:
    """Writes two files of 2 MB in parts of 64 KiB in turns, and gives their names and data."""
    rng = random.Random(7)
    files = {"interleaved one.bin": rng.randbytes(2_000_000), "interleaved two.bin": rng.randbytes(2_000_000)}
    handles = {name: open(folder / name, "wb") for name in files}
    try:
        for at in range(0, 2_000_000, 65536):
            for name, data in files.items():
                handles[name].write(data[at:at + 65536])
                handles[name].flush()
                os.fsync(handles[name].fileno())
    finally:
        for h in handles.values():
            h.close()
    return files


def main() -> int:
    """Makes each volume, fills it and deletes files through the kernel driver, and compares the deleted list."""
    if len(sys.argv) != 3:
        print(__doc__)
        return 2
    tool = sys.argv[1]
    work = pathlib.Path(sys.argv[2]).resolve()
    if work.exists():
        shutil.rmtree(work)
    work.mkdir(parents=True)
    src = work / "src"
    src.mkdir()
    make_tree(src)
    gone_files = ["Holiday photo.jpg", "A long file name with spaces and more than fifteen letters.data",
                  "Grüße äöü €.txt", "empty.bin"]
    failures = 0
    for name, cluster in VOLUMES:
        image = work / f"{name}.img"
        with open(image, "wb") as f:
            f.truncate(VOLUME_BYTES)
        subprocess.run(["mkfs.exfat", "-c", cluster, "-L", f"Dub {name}", str(image)], check=True,
                       capture_output=True)
        mount = work / f"mnt-{name}"
        mount.mkdir()
        ids = f"uid={os.getuid()},gid={os.getgid()}"
        subprocess.run(["sudo", "mount", "-t", "exfat", "-o", f"loop,{ids}", str(image), str(mount)], check=True)
        try:
            for item in sorted(src.iterdir()):
                if item.is_dir():
                    shutil.copytree(item, mount / item.name)
                else:
                    shutil.copyfile(item, mount / item.name)
            big = write_in_turns(mount)
            os.sync()
            for gone in gone_files:
                (mount / gone).unlink()
            (mount / "interleaved one.bin").unlink()
            shutil.rmtree(mount / "Old Folder")
        finally:
            subprocess.run(["sudo", "umount", str(mount)], check=True)
        expected = {}
        for path in [src / n for n in gone_files] + sorted((src / "Old Folder").iterdir()):
            data = path.read_bytes()
            if data:
                expected["/" + path.relative_to(src).as_posix()] = f"{len(data)}\t{fnv1a(data)}"
        one = big["interleaved one.bin"]
        expected["/interleaved one.bin"] = f"{len(one)}\t{fnv1a(one)}"
        out = subprocess.run([tool, "exfat-deleted", str(image)], capture_output=True, check=False)
        live = subprocess.run([tool, "exfat-files", str(image)], capture_output=True, check=False)
        if out.returncode != 0 or live.returncode != 0:
            print(f"{name}: dc_disc_image failed: {(out.stderr + live.stderr).decode(errors='replace')}")
            failures += 1
            continue
        got = {}
        folders = set()
        low = []
        for line in out.stdout.decode("utf-8").splitlines():
            fields = line.split("\t")
            if fields[1] == "d":
                folders.add(fields[0])
                continue
            got[fields[0]] = f"{fields[3]}\t{fields[4]}"
            if fields[2] == "low":
                low.append(fields[0])
        live_paths = sorted(line.split("\t")[0] for line in live.stdout.decode("utf-8").splitlines()[1:])
        problems = []
        if got != expected:
            problems += [f"missing: {p}\t{v}" for p, v in sorted(expected.items()) if got.get(p) != v]
            problems += [f"extra:   {p}\t{v}" for p, v in sorted(got.items()) if expected.get(p) != v]
        if "/Old Folder" not in folders:
            problems.append("missing: the folder /Old Folder")
        problems += [f"low confidence: {p}" for p in low]
        if live_paths != ["/interleaved two.bin", "/keep.txt"]:
            problems.append(f"live files: {live_paths!r}")
        if problems:
            failures += 1
            print(f"{name}: DIFFERENT")
            for p in problems[:40]:
                print(f"  {p}")
        else:
            print(f"{name}: OK ({len(got)} deleted files, {len(folders)} deleted folders)")
    print("All deleted-file lists agree" if failures == 0 else f"{failures} volumes differ")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
