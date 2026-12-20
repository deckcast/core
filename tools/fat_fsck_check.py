#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Checks the FAT and exFAT consistency checks against the volumes and the fsck tools of Linux.

FAT12, FAT16 and FAT32: mkfs.fat makes an empty volume and mtools fills it
(folders, many files with long names, a large random file, then deletes half of
the files). exFAT: mkfs.exfat makes volumes with clusters of 4096 and 32768
bytes, and exfat-fuse fills them through a loop device (this needs sudo, FUSE
and losetup); two files that grow in turns get FAT chains.

Each volume must be clean with no warning for "dc_disc_image check", and
fsck.fat -n or fsck.exfat -n must also give it as clean.

Then the script damages copies of each volume in known ways. The check must
give the code of each damage, and the fsck tool of Linux must also find an
error in the copy (exit code not 0, or for two warnings the notice of
fsck.fat), so that both tools agree:
- FAT: "fat-copies-differ", "chain-short", "lfn-checksum", "dot-entry",
  "cross-link" and (FAT32) "boot-backup-differs";
- exFAT: "boot-checksum", "set-checksum", "bitmap-free-in-use" and
  "chain-loop".

Usage: fat_fsck_check.py DC_DISC_IMAGE WORK_FOLDER
"""

import json
import os
import pathlib
import shutil
import struct
import subprocess
import sys

FAT_VOLUMES = [
    # (name, FAT bits, volume bytes, extra mkfs.fat arguments)
    ("fat12", 12, 4 << 20, []),
    ("fat16", 16, 48 << 20, []),
    ("fat32", 32, 96 << 20, ["-s", "1"]),
]

EXFAT_VOLUMES = [
    # (name, cluster bytes)
    ("exfat4k", 4096),
    ("exfat32k", 32768),
]

EXFAT_BYTES = 128 << 20

RANDOM_BYTES = 300000


def run(args: list, **kw) -> subprocess.CompletedProcess:
    """Runs a command and stops the script when it fails."""
    return subprocess.run(args, check=True, capture_output=True, **kw)


def check(tool: str, image: pathlib.Path) -> dict:
    """Runs the check and gives its JSON report."""
    out = subprocess.run([tool, "check", str(image), "--json"], capture_output=True, check=False)
    if out.returncode not in (0, 4):
        raise RuntimeError(f"dc_disc_image check failed ({out.returncode}): {out.stderr.decode(errors='replace')}")
    return json.loads(out.stdout)


# fsck.fat gives these two kinds of damage as notices with exit code 0; the check gives them as warnings.
FSCK_NOTICES = {
    "lfn-checksum": "Wrong checksum for long file name",
    "boot-backup-differs": "differences between boot sector and its backup",
}


def fsck_finds_errors(fat: bool, image: pathlib.Path, what: str = "") -> bool:
    """Runs fsck.fat -n or fsck.exfat -n, which do not write, and tells if it found an error (or the notice of the
    damage)."""
    tool = "fsck.fat" if fat else "fsck.exfat"
    out = subprocess.run([tool, "-n", str(image)], capture_output=True, check=False)
    notice = FSCK_NOTICES.get(what)
    return out.returncode != 0 or (notice is not None and notice in out.stdout.decode(errors="replace"))


def fill_fat(image: pathlib.Path, work: pathlib.Path) -> None:
    """Fills a FAT volume with mtools."""
    env = dict(os.environ, MTOOLS_SKIP_CHECK="1")
    run(["mmd", "-i", str(image), "::/Folder A", "::/Folder A/Sub folder"], env=env)
    data = work / "random.bin"
    data.write_bytes(os.urandom(RANDOM_BYTES))
    run(["mcopy", "-i", str(image), str(data), "::/Folder A/Sub folder/random data.bin"], env=env)
    small = work / "small.txt"
    small.write_text("a small file\n")
    run(["mcopy", "-i", str(image), str(small), "::/A.TXT"], env=env)
    names = []
    for i in range(1, 121):
        small.write_text(f"file {i}\n")
        name = f"::/Folder A/file number {i}.txt"
        run(["mcopy", "-i", str(image), str(small), name], env=env)
        names.append(name)
    run(["mdel", "-i", str(image), *names[::2]], env=env)


def fill_exfat(mount: pathlib.Path, cluster: int) -> None:
    """Fills an exFAT volume through the exfat-fuse mount."""
    deep = mount / "Folder A" / "Sub folder" / "Deep"
    deep.mkdir(parents=True)
    (mount / "Folder A" / "Sub folder" / "random.bin").write_bytes(os.urandom(3 << 20))
    for i in range(1, 601):
        (mount / "Folder A" / f"file number {i} with a long name.txt").write_text(f"file {i}\n")
    for i in range(1, 601, 2):
        (mount / "Folder A" / f"file number {i} with a long name.txt").unlink()
    (mount / "Grüße äöü €.txt").write_text("unicode name\n")
    for i in range(100):
        (deep / f"folder {i}").mkdir()
    # Two files that grow in turns are not contiguous, so they get FAT chains.
    for _ in range(40):
        for name in ("frag1.bin", "frag2.bin"):
            with open(mount / name, "ab") as f:
                f.write(os.urandom(cluster))


LOOP_DEVICES = {}


def mount_exfat(image: pathlib.Path, mount: pathlib.Path) -> None:
    """Mounts an exFAT volume with the exFAT driver of the Linux kernel through a loop mount, or, when the kernel has
    no exFAT driver, with exfat-fuse on a loop device."""
    ids = f"uid={os.getuid()},gid={os.getgid()}"
    kernel = subprocess.run(["sudo", "mount", "-t", "exfat", "-o", f"loop,{ids}", str(image), str(mount)],
                            capture_output=True, check=False)
    if kernel.returncode == 0:
        return
    device = run(["sudo", "losetup", "-f", "--show", str(image)]).stdout.decode().strip()
    LOOP_DEVICES[mount] = device
    run(["sudo", "mount.exfat-fuse", "-o", ids, device, str(mount)])


def unmount_exfat(mount: pathlib.Path) -> None:
    """Unmounts the volume and frees its loop device."""
    run(["sudo", "umount", str(mount)])
    device = LOOP_DEVICES.pop(mount, None)
    if device is not None:
        run(["sudo", "losetup", "-d", device])


def fat_layout(data: bytes) -> dict:
    """Gives the fields of a FAT boot sector that the damage needs."""
    sector = struct.unpack_from("<H", data, 11)[0]
    reserved = struct.unpack_from("<H", data, 14)[0]
    fats = data[16]
    root_entries = struct.unpack_from("<H", data, 17)[0]
    sectors = struct.unpack_from("<H", data, 19)[0] or struct.unpack_from("<I", data, 32)[0]
    fat_sectors = struct.unpack_from("<H", data, 22)[0] or struct.unpack_from("<I", data, 36)[0]
    return {
        "sector": sector,
        "fat": reserved * sector,
        "fat_bytes": fat_sectors * sector,
        "fats": fats,
        "root_entries": root_entries,
        "sectors": sectors,
    }


def damaged_fat(work: pathlib.Path, image: pathlib.Path, what: str) -> pathlib.Path:
    """Makes a copy of a FAT volume with one kind of damage."""
    data = bytearray(image.read_bytes())
    lay = fat_layout(bytes(data))
    short = data.find(b"RANDOM~1BIN")
    if what == "fat-copies-differ":
        data[lay["fat"] + lay["fat_bytes"] + 4] ^= 0x01
    elif what == "chain-short":
        size = struct.unpack_from("<I", data, short + 28)[0]
        struct.pack_into("<I", data, short + 28, size * 4)
    elif what == "lfn-checksum":
        data[short + 7] = ord("7")
    elif what == "dot-entry":
        at = data.find(b"..         \x10")
        data[at + 26] ^= 0x01
    elif what == "cross-link":
        small = data.find(b"A       TXT")
        data[small + 26:small + 28] = data[short + 26:short + 28]
        data[small + 20:small + 22] = data[short + 20:short + 22]
    elif what == "boot-backup-differs":
        data[6 * lay["sector"] + 67] ^= 0xFF
    out = work / f"{image.stem}-{what}.img"
    out.write_bytes(data)
    return out


def exfat_layout(data: bytes) -> dict:
    """Gives the fields of an exFAT boot sector and the places of the allocation bitmap."""
    sector = 1 << data[108]
    cluster = sector << data[109]
    fat = struct.unpack_from("<I", data, 80)[0] * sector
    heap = struct.unpack_from("<I", data, 88)[0] * sector
    root = struct.unpack_from("<I", data, 96)[0]
    root_at = heap + (root - 2) * cluster
    bitmap = None
    for at in range(root_at, root_at + cluster, 32):
        if data[at] == 0x81:
            bitmap = heap + (struct.unpack_from("<I", data, at + 20)[0] - 2) * cluster
            break
    return {"sector": sector, "cluster": cluster, "fat": fat, "heap": heap, "bitmap": bitmap}


def first_cluster_of(data: bytes, name: str) -> tuple:
    """Finds the entry set of a name and gives its first cluster and its NoFatChain flag."""
    at = data.find(name.encode("utf-16-le"))
    name_entry = at - 2
    stream = name_entry - 32
    assert data[stream] == 0xC0, "the File Name entry does not follow a Stream Extension entry"
    return struct.unpack_from("<I", data, stream + 20)[0], (data[stream + 1] & 0x02) != 0


def damaged_exfat(work: pathlib.Path, image: pathlib.Path, what: str) -> pathlib.Path:
    """Makes a copy of an exFAT volume with one kind of damage."""
    data = bytearray(image.read_bytes())
    lay = exfat_layout(bytes(data))
    if what == "boot-checksum":
        data[100] ^= 0xFF
    elif what == "set-checksum":
        at = data.find("random.bin".encode("utf-16-le"))
        data[at] ^= 0x01
    elif what == "bitmap-free-in-use":
        data[lay["bitmap"]] = 0
    elif what == "chain-loop":
        for name in ("frag1.bin", "frag2.bin"):
            first, contiguous = first_cluster_of(bytes(data), name)
            if not contiguous:
                second = struct.unpack_from("<I", data, lay["fat"] + 4 * first)[0]
                struct.pack_into("<I", data, lay["fat"] + 4 * second, first)
                break
        else:
            raise RuntimeError("exfat-fuse wrote no file with a FAT chain")
    out = work / f"{image.stem}-{what}.img"
    out.write_bytes(data)
    return out


def verify(tool: str, name: str, image: pathlib.Path, fat: bool, damage) -> int:
    """Checks the clean volume, then each damaged copy. Gives the number of failures."""
    failures = 0
    report = check(tool, image)
    bad = [f for f in report["findings"] if f["level"] != "info"]
    if not report["clean"] or bad:
        failures += 1
        print(f"{name}: the volume is not clean:")
        for f in bad:
            print(f"  {f['level']} {f['code']}: {f['text']}")
    elif fsck_finds_errors(fat, image):
        failures += 1
        print(f"{name}: the check gives a clean volume, but the fsck tool finds errors")
    else:
        print(f"{name}: clean, {report['stats']['files']} files, {report['stats']['folders']} folders")
    for what, make in damage:
        copy = make(what)
        got = check(tool, copy)
        if got["counts"].get(what, 0) == 0:
            failures += 1
            print(f"{name}: the check did not find {what}: {sorted(got['counts'])}")
        elif not fsck_finds_errors(fat, copy, what):
            failures += 1
            print(f"{name}: the check found {what}, but the fsck tool found no error")
        copy.unlink()
    return failures


def main() -> int:
    """Makes and fills each volume, checks it, then checks the damaged copies."""
    if len(sys.argv) != 3:
        print(__doc__)
        return 2
    tool = sys.argv[1]
    work = pathlib.Path(sys.argv[2]).resolve()
    if work.exists():
        shutil.rmtree(work)
    work.mkdir(parents=True)
    failures = 0
    for name, bits, size, extra in FAT_VOLUMES:
        image = work / f"{name}.img"
        with open(image, "wb") as f:
            f.truncate(size)
        run(["mkfs.fat", "-F", str(bits), *extra, "-n", name.upper(), str(image)])
        fill_fat(image, work)
        kinds = ["fat-copies-differ", "chain-short", "lfn-checksum", "dot-entry", "cross-link"]
        if bits == 32:
            kinds.append("boot-backup-differs")
        failures += verify(tool, name, image, True,
                           [(k, lambda what, i=image: damaged_fat(work, i, what)) for k in kinds])
    for name, cluster in EXFAT_VOLUMES:
        image = work / f"{name}.img"
        with open(image, "wb") as f:
            f.truncate(EXFAT_BYTES)
        run(["mkfs.exfat", "-c", str(cluster), "-L", "CHECK", str(image)])
        mount = work / f"mnt-{name}"
        mount.mkdir()
        mount_exfat(image, mount)
        try:
            fill_exfat(mount, cluster)
        finally:
            unmount_exfat(mount)
        kinds = ["boot-checksum", "set-checksum", "bitmap-free-in-use", "chain-loop"]
        failures += verify(tool, name, image, False,
                           [(k, lambda what, i=image: damaged_exfat(work, i, what)) for k in kinds])
    if failures:
        print(f"{failures} failures")
        return 1
    print("All volumes agree")
    return 0


if __name__ == "__main__":
    sys.exit(main())
