#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Checks the HFS, HFS+ and HFSX consistency checks against fsck_hfs.

macOS: hdiutil makes raw volumes of a source tree (HFS+, journaled HFS+ and
case-sensitive HFSX) with folders, 300 files, a large file, a name that is
not ASCII, a symbolic link and a hard link. fsck_hfs -fn checks each volume
through hdiutil attach -nomount.

Linux: mkfs.hfsplus makes HFS+, journaled HFS+ and HFSX volumes. When the
kernel has the hfsplus driver, a loop mount fills them with a tree; else (and
for the journaled volume, which the driver mounts read-only) they stay as
mkfs.hfsplus makes them. hformat and hcopy (hfsutils) make and fill
an HFS volume. fsck.hfsplus -fn and fsck.hfs -fn check them. hfsutils writes
values in reserved fields of the catalog records that fsck_hfs reports; the
script ignores that message, and the message for free B-tree nodes that
hfsutils does not erase (the check gives them as info).

Each volume must be clean with no warning for "dc_disc_image check", and
fsck_hfs must also give it as clean. Then the script damages copies of each
volume in known ways. The check must give the code of each damage, and
fsck_hfs must also find an error in the copy, so that both tools agree:
"volume-free-count", "volume-file-count", "bitmap-free-in-use",
"bitmap-lost", "btree-node", "btree-map" and "folder-valence" (for HFS, not the
first one: fsck_hfs does not compare the free blocks of HFS).

For HFS+ and HFSX, a dry run of "dc_disc_image repair" must plan no change on
each clean volume. Then "dc_disc_image repair" repairs each damaged copy; the
check must then give it as clean with no warning, and fsck_hfs must agree.

Usage: hfs_fsck_check.py DC_DISC_IMAGE WORK_FOLDER
"""

import json
import os
import pathlib
import platform
import random
import re
import shutil
import struct
import subprocess
import sys

MAC = platform.system() == "Darwin"
VOLUME_BYTES = 64 << 20
LABEL = "DC Check"
# fsck_hfs reports the reserved fields that hfsutils fills, and the free B-tree nodes that hfsutils does not erase
# (the check gives them as info); the volume has no other damage.
IGNORED = ("Reserved fields in the catalog record have incorrect data", "Unused node is not erased")
DAMAGE = ["volume-free-count", "volume-file-count", "bitmap-free-in-use", "bitmap-lost", "btree-node", "btree-map",
          "folder-valence"]


def run(args: list, **kw) -> subprocess.CompletedProcess:
    """Runs a command and stops the script when it fails."""
    return subprocess.run(args, check=True, capture_output=True, **kw)


def check(tool: str, image: pathlib.Path) -> dict:
    """Runs the check and gives its JSON report."""
    out = subprocess.run([tool, "check", str(image), "--json"], capture_output=True, check=False)
    if out.returncode not in (0, 4):
        raise RuntimeError(f"dc_disc_image check failed ({out.returncode}): {out.stderr.decode(errors='replace')}")
    return json.loads(out.stdout)


def repair(tool: str, image: pathlib.Path, dry_run: bool = False) -> tuple:
    """Runs the repair (or its dry run) and gives its exit code and its JSON report."""
    out = subprocess.run([tool, "repair", str(image), "--dry-run" if dry_run else "--yes", "--json"],
                         capture_output=True, check=False)
    if out.returncode not in (0, 4):
        raise RuntimeError(f"dc_disc_image repair failed ({out.returncode}): {out.stderr.decode(errors='replace')}")
    return out.returncode, json.loads(out.stdout)


def fsck_finds_errors(image: pathlib.Path, hfs: bool) -> bool:
    """Runs fsck_hfs -fn, which does not write, and tells if it found an error other than the ignored message."""
    if MAC:
        attach = run(["hdiutil", "attach", "-nomount", "-imagekey", "diskimage-class=CRawDiskImage", str(image)])
        device = attach.stdout.decode().split()[0]
        try:
            out = subprocess.run(["fsck_hfs", "-fn", device], capture_output=True, check=False, timeout=300)
        finally:
            run(["hdiutil", "detach", device])
    else:
        tool = "fsck.hfs" if hfs else "fsck.hfsplus"
        out = subprocess.run([tool, "-fn", str(image)], capture_output=True, check=False, timeout=300)
    if out.returncode == 0:
        return False
    text = out.stdout.decode(errors="replace") + out.stderr.decode(errors="replace")
    lines = [line.strip() for line in text.splitlines()]
    errors = [line for line in lines if line and not line.startswith(("**", "Executing", "The volume name", "("))
              and not line.startswith(IGNORED)]
    return bool(errors)


def make_tree(root: pathlib.Path, hfs: bool) -> None:
    """Writes the source tree (Mac OS Standard names have at most 31 characters)."""
    rng = random.Random(2026)
    sub = root / "Folder A" / "Sub folder"
    sub.mkdir(parents=True)
    (sub / "random.bin").write_bytes(rng.randbytes(300000))
    (root / "small.txt").write_bytes(b"a small file\n")
    many = root / "Many"
    many.mkdir()
    for i in range(300):
        (many / f"file {i:03d}.txt").write_bytes(rng.randbytes(rng.randrange(1, 3000)))
    if not hfs:
        (root / "Grüße äöü.txt").write_bytes(b"not ASCII\n")
        os.symlink("small.txt", root / "symlink")
        os.link(root / "small.txt", root / "Folder A" / "hard link.txt")


def make_volumes(work: pathlib.Path) -> list:
    """Makes the volumes and gives (name, image, HFS) for each."""
    src = work / "src"
    src.mkdir()
    make_tree(src, False)
    out = []
    if MAC:
        for name, fs in [("hfsplus", "HFS+"), ("journaled", "Journaled HFS+"), ("hfsx", "Case-sensitive HFS+")]:
            image = work / f"{name}.dmg"
            run(["hdiutil", "create", "-quiet", "-fs", fs, "-layout", "NONE", "-volname", LABEL, "-srcfolder",
                 str(src), "-size", "64m", "-format", "UDRW", "-ov", str(image)])
            out.append((name, image, False))
        return out
    for name, extra in [("hfsplus", []), ("journaled", ["-J"]), ("hfsx", ["-s"]), ("hfsplus512", ["-b", "512"])]:
        image = work / f"{name}.img"
        with open(image, "wb") as f:
            f.truncate(VOLUME_BYTES)
        run(["mkfs.hfsplus", *extra, "-v", LABEL, str(image)])
        mount = work / f"mnt-{name}"
        mount.mkdir()
        ids = f"uid={os.getuid()},gid={os.getgid()}"
        mounted = subprocess.run(["sudo", "mount", "-t", "hfsplus", "-o", f"loop,{ids}", str(image), str(mount)],
                                 capture_output=True, check=False)
        if mounted.returncode == 0:
            try:
                shutil.copytree(src, mount, symlinks=True, dirs_exist_ok=True)
            except (OSError, shutil.Error):
                # The hfsplus driver mounts a journaled volume read-only: it does not write the journal.
                print(f"{name}: the kernel mounts the volume read-only, so it stays as mkfs.hfsplus made it")
            finally:
                run(["sudo", "umount", str(mount)])
        else:
            print(f"{name}: the kernel has no hfsplus driver, so the volume stays as mkfs.hfsplus made it")
        out.append((name, image, False))
    # HFS: hformat and hcopy of hfsutils.
    hsrc = work / "hsrc"
    hsrc.mkdir()
    make_tree(hsrc, True)
    image = work / "hfs.img"
    with open(image, "wb") as f:
        f.truncate(16 << 20)
    run(["hformat", "-l", LABEL, str(image)], stdin=subprocess.DEVNULL)
    try:
        for folder in [":Folder A", ":Folder A:Sub folder", ":Many"]:
            run(["hmkdir", folder])
        run(["hcopy", "-r", str(hsrc / "Folder A" / "Sub folder" / "random.bin"), ":Folder A:Sub folder:random.bin"])
        run(["hcopy", "-r", str(hsrc / "small.txt"), ":small.txt"])
        for path in sorted((hsrc / "Many").iterdir()):
            run(["hcopy", "-r", str(path), ":Many:" + path.name])
        for path in sorted((hsrc / "Many").iterdir())[::3]:
            run(["hdel", ":Many:" + path.name])
    finally:
        run(["humount"])
    out.append(("hfs", image, True))
    return out


def layout(data: bytes, hfs: bool) -> dict:
    """Gives the places that the damage needs: the header, the bitmap and the catalog."""
    if hfs:
        bs = struct.unpack_from(">I", data, 1024 + 20)[0]
        first = struct.unpack_from(">H", data, 1024 + 28)[0] * 512
        catalog = first + struct.unpack_from(">H", data, 1024 + 150)[0] * bs
        bitmap = struct.unpack_from(">H", data, 1024 + 14)[0] * 512
        blocks = struct.unpack_from(">H", data, 1024 + 18)[0]
        return {"bs": bs, "first": first, "catalog": catalog, "bitmap": bitmap, "blocks": blocks,
                "catalog_block": struct.unpack_from(">H", data, 1024 + 150)[0]}
    bs = struct.unpack_from(">I", data, 1024 + 40)[0]
    return {"bs": bs, "first": 0, "catalog": struct.unpack_from(">I", data, 1024 + 272 + 16)[0] * bs,
            "bitmap": struct.unpack_from(">I", data, 1024 + 112 + 16)[0] * bs,
            "blocks": struct.unpack_from(">I", data, 1024 + 44)[0],
            "catalog_block": struct.unpack_from(">I", data, 1024 + 272 + 16)[0]}


def damaged(work: pathlib.Path, image: pathlib.Path, hfs: bool, what: str) -> pathlib.Path:
    """Makes a copy of a volume with one kind of damage."""
    data = bytearray(image.read_bytes())
    lay = layout(bytes(data), hfs)
    node_size = struct.unpack_from(">H", data, lay["catalog"] + 14 + 18)[0]
    first_leaf = struct.unpack_from(">I", data, lay["catalog"] + 14 + 10)[0]
    leaf = lay["catalog"] + first_leaf * node_size
    if what == "volume-free-count":
        if hfs:
            struct.pack_into(">H", data, 1024 + 34, struct.unpack_from(">H", data, 1024 + 34)[0] - 7)
        else:
            struct.pack_into(">I", data, 1024 + 48, struct.unpack_from(">I", data, 1024 + 48)[0] - 7)
    elif what == "volume-file-count":
        at = 1024 + (84 if hfs else 32)
        struct.pack_into(">I", data, at, struct.unpack_from(">I", data, at)[0] + 3)
    elif what == "bitmap-free-in-use":
        block = lay["catalog_block"]
        data[lay["bitmap"] + block // 8] &= ~(0x80 >> (block % 8)) & 0xFF
    elif what == "bitmap-lost":
        block = lay["blocks"] * 3 // 4
        data[lay["bitmap"] + block // 8] |= 0x80 >> (block % 8)
    elif what == "btree-node":
        data[leaf + 8] = 0x05
    elif what == "btree-map":
        start = struct.unpack_from(">H", data, lay["catalog"] + node_size - 6)[0]
        data[lay["catalog"] + start] &= 0x7F  # The bit of the header node, which is always in use.
    elif what == "folder-valence":
        # The first record of the first leaf is the record of the root folder (its key has the parent ID 1).
        rec = leaf + struct.unpack_from(">H", data, leaf + node_size - 2)[0]
        if hfs:
            key = 1 + data[rec]
            at = rec + key + (key & 1) + 4
            struct.pack_into(">H", data, at, struct.unpack_from(">H", data, at)[0] + 2)
        else:
            at = rec + 2 + struct.unpack_from(">H", data, rec)[0] + 4
            struct.pack_into(">I", data, at, struct.unpack_from(">I", data, at)[0] + 2)
    out = work / f"{image.stem}-{what}{image.suffix}"
    out.write_bytes(data)
    return out


def verify(tool: str, work: pathlib.Path, name: str, image: pathlib.Path, hfs: bool) -> int:
    """Checks the clean volume, then each damaged copy. Gives the number of failures."""
    failures = 0
    report = check(tool, image)
    bad = [f for f in report["findings"] if f["level"] != "info"]
    if not report["clean"] or bad:
        failures += 1
        print(f"{name}: the volume is not clean:")
        for f in bad:
            print(f"  {f['level']} {f['code']}: {f['text']}")
    elif fsck_finds_errors(image, hfs):
        failures += 1
        print(f"{name}: the check gives a clean volume, but fsck_hfs finds errors")
    else:
        print(f"{name}: clean, {report['stats']['files']} files, {report['stats']['folders']} folders")
    if not hfs:
        _, planned = repair(tool, image, dry_run=True)
        if planned["actions"]:
            failures += 1
            print(f"{name}: the repair plans changes on a clean volume: {planned['actions']}")
    # fsck_hfs does not compare the free block count of an HFS master directory block with the bitmap.
    for what in [d for d in DAMAGE if not (hfs and d == "volume-free-count")]:
        copy = damaged(work, image, hfs, what)
        got = check(tool, copy)
        if got["counts"].get(what, 0) == 0:
            failures += 1
            print(f"{name}: the check did not find {what}: {sorted(got['counts'])}")
        elif not fsck_finds_errors(copy, hfs):
            failures += 1
            print(f"{name}: the check found {what}, but fsck_hfs found no error")
        elif not hfs:
            failures += verify_repair(tool, name, copy, what)
        copy.unlink()
    return failures


def verify_repair(tool: str, name: str, copy: pathlib.Path, what: str) -> int:
    """Repairs a damaged copy, then requires a clean check with no warning and a clean fsck_hfs. Gives 1 for a
    failure."""
    code, report = repair(tool, copy)
    after = check(tool, copy)
    bad = [f for f in after["findings"] if f["level"] != "info"]
    if code != 0 or not after["clean"] or bad:
        print(f"{name}: the repair of {what} did not make the volume clean:")
        for f in bad:
            print(f"  {f['level']} {f['code']}: {f['text']}")
        return 1
    if fsck_finds_errors(copy, False):
        print(f"{name}: after the repair of {what}, fsck_hfs finds errors")
        return 1
    print(f"{name}: repaired {what} with {len(report['actions'])} changes")
    return 0


def main() -> int:
    """Makes the volumes, checks each one, then checks the damaged copies."""
    if len(sys.argv) != 3:
        print(__doc__)
        return 2
    tool = sys.argv[1]
    work = pathlib.Path(sys.argv[2]).resolve()
    if work.exists():
        shutil.rmtree(work)
    work.mkdir(parents=True)
    failures = 0
    for name, image, hfs in make_volumes(work):
        failures += verify(tool, work, name, image, hfs)
    if failures:
        print(f"{failures} failures")
        return 1
    print("All volumes agree")
    return 0


if __name__ == "__main__":
    sys.exit(main())
