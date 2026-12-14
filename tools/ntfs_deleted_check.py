#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Checks the deleted-file scan of the NTFS reader against ntfs-3g, which is a black box here.

For clusters of 512 and 4096 bytes, mkntfs makes an empty volume, and ntfs-3g
mounts it (this needs sudo and FUSE). The script copies files and a folder
into it, then deletes some files and the folder with its files. "dc_disc_image
ntfs-deleted" lists the deleted items after the unmount. Each deleted file with
data must be in the list with its path, its size and the hash of its data, with
a high confidence, and the list must have no other files. The deleted folder
must be in the list. "dc_disc_image ntfs-files" must still give the live files.

Usage: ntfs_deleted_check.py DC_DISC_IMAGE WORK_FOLDER
"""

import os
import pathlib
import random
import shutil
import subprocess
import sys

VOLUMES = [
    # (name, mkntfs cluster size)
    ("c512", 512),
    ("c4096", 4096),
]

VOLUME_BYTES = 64 << 20


def fnv1a(data: bytes) -> str:
    """Gives the FNV-1a 64-bit hash of data as 16 hexadecimal digits."""
    h = 0xCBF29CE484222325
    for b in data:
        h = ((h ^ b) * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
    return f"{h:016x}"


def make_tree(root: pathlib.Path) -> None:
    """Makes the source tree: small files (in their MFT records), large files (in runs) and a folder to delete."""
    rng = random.Random(2026)
    (root / "keep.txt").write_bytes(b"This file stays\r\n")
    (root / "tiny.txt").write_bytes(rng.randbytes(60))
    (root / "Holiday photo.jpg").write_bytes(b"\xff\xd8\xff\xe0" + rng.randbytes(90000))
    (root / "Grüße äöü €.bin").write_bytes(rng.randbytes(700000))
    (root / "empty.bin").write_bytes(b"")
    old = root / "Old Folder"
    old.mkdir()
    for i in range(30):
        (old / f"old file {i:02d}.dat").write_bytes(rng.randbytes(rng.randrange(1, 20000)))


def main() -> int:
    """Makes each volume, fills it and deletes files through ntfs-3g, and compares the deleted list."""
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
    gone_files = ["tiny.txt", "Holiday photo.jpg", "Grüße äöü €.bin", "empty.bin"]
    failures = 0
    for name, cluster in VOLUMES:
        image = work / f"{name}.img"
        with open(image, "wb") as f:
            f.truncate(VOLUME_BYTES)
        subprocess.run(["mkntfs", "-F", "-Q", "-q", "-c", str(cluster), "-L", f"Dub {name}", str(image)],
                       check=True, capture_output=True)
        mount = work / f"mnt-{name}"
        mount.mkdir()
        ids = f"uid={os.getuid()},gid={os.getgid()}"
        subprocess.run(["sudo", "ntfs-3g", "-o", ids, str(image), str(mount)], check=True)
        try:
            for item in sorted(src.iterdir()):
                if item.is_dir():
                    shutil.copytree(item, mount / item.name)
                else:
                    shutil.copyfile(item, mount / item.name)
            os.sync()
            for gone in gone_files:
                (mount / gone).unlink()
            shutil.rmtree(mount / "Old Folder")
        finally:
            subprocess.run(["sudo", "umount", str(mount)], check=True)
        expected = {}
        for path in [src / n for n in gone_files] + sorted((src / "Old Folder").iterdir()):
            data = path.read_bytes()
            if data:
                expected["/" + path.relative_to(src).as_posix()] = f"high\t{len(data)}\t{fnv1a(data)}"
        out = subprocess.run([tool, "ntfs-deleted", str(image)], capture_output=True, check=False)
        live = subprocess.run([tool, "ntfs-files", str(image)], capture_output=True, check=False)
        if out.returncode != 0 or live.returncode != 0:
            print(f"{name}: dc_disc_image failed: {(out.stderr + live.stderr).decode(errors='replace')}")
            failures += 1
            continue
        got = {}
        folders = set()
        for line in out.stdout.decode("utf-8").splitlines():
            fields = line.split("\t")
            if fields[1] == "d":
                folders.add(fields[0])
            else:
                got[fields[0]] = "\t".join(fields[2:])
        live_paths = sorted(line.split("\t")[0] for line in live.stdout.decode("utf-8").splitlines()[1:])
        problems = []
        problems += [f"missing: {p}\t{v}" for p, v in sorted(expected.items()) if got.get(p) != v]
        problems += [f"extra:   {p}\t{v}" for p, v in sorted(got.items()) if expected.get(p) != v]
        if "/Old Folder" not in folders:
            problems.append(f"missing: the folder /Old Folder (folders {sorted(folders)!r})")
        if live_paths != ["/keep.txt"]:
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
