#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Checks the NTFS consistency check against volumes of mkntfs and ntfs-3g, which are black boxes here.

For clusters of 512, 4096 and 65536 bytes (and one volume with compression on),
mkntfs makes an empty volume and ntfs-3g mounts it (this needs sudo and FUSE).
The script makes folders, many files (so that the indexes have INDX blocks in
more than one level), a large random file, a hard link, a sparse file, an
alternate data stream, compressed files, renames, and deletes half of the
files. After the unmount, "dc_disc_image check VOLUME --json" must give a clean
volume with no warning.

Then the script damages copies of each volume in known ways, and the check must
give the code of each damage:
- a torn MFT record of a file (the last bytes of its first 512-byte stride):
  "record-torn";
- a changed byte in record 3 of $MFTMirr: "mirror-differs";
- a changed serial number in the backup boot sector: "boot-backup-differs";
- a changed byte of the first security descriptor of $SDS: "secure-sds-hash";
- a changed byte of the object ID of a file: "object-id-stale".

Usage: ntfs_fsck_check.py DC_DISC_IMAGE WORK_FOLDER
"""

import json
import os
import pathlib
import shutil
import struct
import subprocess
import sys

VOLUMES = [
    # (name, mkntfs cluster size, extra mkntfs arguments)
    ("c512", 512, []),
    ("c4096", 4096, []),
    ("c65536", 65536, []),
    ("compressed", 4096, ["-C"]),
]

VOLUME_BYTES = 192 << 20

OBJECT_ID = bytes.fromhex("0123456789abcdef0123456789abcdef")


def fill(mount: pathlib.Path) -> None:
    """Writes the tree of the test through the ntfs-3g mount."""
    deep = mount / "Folder A" / "Sub folder" / "Deep"
    deep.mkdir(parents=True)
    many = mount / "Many files"
    many.mkdir()
    for i in range(1500):
        (many / f"file number {i:04d}.txt").write_text(f"file {i}\n" * (i % 7))
    for i in range(0, 1500, 2):
        (many / f"file number {i:04d}.txt").unlink()
    data = os.urandom(5 << 20)
    (deep / "random.bin").write_bytes(data)
    os.link(deep / "random.bin", mount / "hard link.bin")
    with open(mount / "sparse.bin", "wb") as f:
        f.seek(40 << 20)
        f.write(b"end")
    (mount / "Grüße äöü €.txt").write_text("unicode name\n")
    (mount / "streams.txt").write_text("main\n")
    (mount / "Folder A" / "before.txt").write_text("rename me\n")
    os.rename(mount / "Folder A" / "before.txt", mount / "Folder A" / "after.txt")
    (mount / "Text.txt").write_bytes(b"compressible text " * 100000)
    for i in range(300):
        (deep / f"folder {i}").mkdir()
    try:
        with open(str(mount / "streams.txt") + ":extra", "wb") as f:
            f.write(b"stream data")
    except OSError:
        pass  # ntfs-3g without streams_interface=windows: the stream is optional.
    # An object ID in $OBJECT_ID and in the $O index of $Extend/$ObjId.
    subprocess.run(["setfattr", "-n", "system.ntfs_object_id", "-v", "0x" + OBJECT_ID.hex(),
                    str(mount / "hard link.bin")], check=True)


def check(tool: str, image: pathlib.Path) -> dict:
    """Runs the check and gives its JSON report."""
    out = subprocess.run([tool, "check", str(image), "--json"], capture_output=True, check=False)
    if out.returncode not in (0, 4):
        raise RuntimeError(f"dc_disc_image check failed ({out.returncode}): {out.stderr.decode(errors='replace')}")
    return json.loads(out.stdout)


def boot_fields(data: bytes) -> tuple:
    """Gives the cluster size, the volume bytes, the byte offsets of $MFT and $MFTMirr and the record size."""
    sector = struct.unpack_from("<H", data, 11)[0]
    cluster = sector * data[13]
    sectors = struct.unpack_from("<Q", data, 0x28)[0]
    mft = struct.unpack_from("<Q", data, 0x30)[0] * cluster
    mirror = struct.unpack_from("<Q", data, 0x38)[0] * cluster
    raw = struct.unpack("<b", data[0x40:0x41])[0]
    record = raw * cluster if raw > 0 else 1 << -raw
    return cluster, sectors * sector, mft, mirror, record


def damaged(work: pathlib.Path, image: pathlib.Path, what: str) -> pathlib.Path:
    """Makes a copy of the volume with one kind of damage."""
    data = bytearray(image.read_bytes())
    _, volume_bytes, mft, mirror, record = boot_fields(bytes(data))
    if what == "record-torn":
        name = "streams.txt".encode("utf-16-le")
        at = data.find(name, mft)
        start = mft + (at - mft) // record * record
        data[start + 510] ^= 0xFF
    elif what == "mirror-differs":
        data[mirror + 3 * record + 300] ^= 0x01
    elif what == "boot-backup-differs":
        data[volume_bytes + 0x48] ^= 0xFF
    elif what == "secure-sds-hash":
        cluster = boot_fields(bytes(data))[0]
        for at in range(0, len(data) - 20, cluster):
            security_id, offset = struct.unpack_from("<IQ", data, at + 4)
            if security_id == 0x100 and offset == 0:
                data[at + 30] ^= 0x01
                break
    elif what == "object-id-stale":
        at = data.find(OBJECT_ID, mft)
        data[at] ^= 0xFF
    out = work / f"{image.stem}-{what}.img"
    out.write_bytes(data)
    return out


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
    for name, cluster, extra in VOLUMES:
        image = work / f"{name}.img"
        with open(image, "wb") as f:
            f.truncate(VOLUME_BYTES)
        subprocess.run(["mkntfs", "-F", "-Q", "-q", "-c", str(cluster), *extra, "-L", f"Check {name}", str(image)],
                       check=True, capture_output=True)
        mount = work / f"mnt-{name}"
        mount.mkdir()
        ids = f"uid={os.getuid()},gid={os.getgid()}"
        subprocess.run(["sudo", "ntfs-3g", "-o", f"{ids},streams_interface=windows", str(image), str(mount)],
                       check=True)
        try:
            fill(mount)
            if extra == ["-C"]:
                # The compression flag of the folder makes ntfs-3g write compressed files below it.
                subprocess.run(["setfattr", "-n", "system.ntfs_attrib_be", "-v", "0x00000800", str(mount)],
                               check=False, capture_output=True)
                (mount / "compressed.txt").write_bytes(b"more compressible text " * 50000)
        finally:
            subprocess.run(["sudo", "umount", str(mount)], check=True)
        report = check(tool, image)
        bad = [f for f in report["findings"] if f["level"] != "info"]
        if not report["clean"] or bad:
            failures += 1
            print(f"{name}: the volume of ntfs-3g is not clean:")
            for f in bad:
                print(f"  {f['level']} {f['code']}: {f['text']}")
        else:
            print(f"{name}: clean, {report['stats']['records_in_use']} records in use, "
                  f"{report['stats']['index_entries']} folder entries")
        for what in ("record-torn", "mirror-differs", "boot-backup-differs", "secure-sds-hash", "object-id-stale"):
            copy = damaged(work, image, what)
            got = check(tool, copy)
            if got["counts"].get(what, 0) == 0:
                failures += 1
                print(f"{name}: the check did not find {what}: {sorted(got['counts'])}")
            copy.unlink()
    if failures:
        print(f"{failures} failures")
        return 1
    print("All volumes agree")
    return 0


if __name__ == "__main__":
    sys.exit(main())
