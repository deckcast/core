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

Then the script damages copies of each volume in the ways of ntfs_damage.py and
changes a byte of the object ID of a file. The check must give the code of each
damage. "dc_disc_image repair --yes" repairs each copy: the check must then give
a clean volume with no warning, "ntfsresize --info" and "ntfsfix -n" must accept
it, and ntfs-3g must read each file, with the same data for all the files that
the damage does not touch.

Usage: ntfs_fsck_check.py DC_DISC_IMAGE WORK_FOLDER
"""

import concurrent.futures
import hashlib
import json
import os
import pathlib
import shutil
import subprocess
import sys
import time

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import ntfs_damage  # noqa: E402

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


def damaged(work: pathlib.Path, image: pathlib.Path, what: str) -> pathlib.Path | None:
    """Makes a copy of the volume with one kind of damage, or gives None when the volume has no structure for it."""
    out = work / f"{image.stem}-{what}.img"
    shutil.copyfile(image, out)
    if what == "object-id-stale":
        data = out.read_bytes()
        at = data.find(OBJECT_ID, ntfs_mft_offset(out))
        with open(out, "r+b") as f:
            f.seek(at)
            f.write(bytes([data[at] ^ 0xFF]))
    elif not ntfs_damage.damage_file(out, what):
        out.unlink()
        return None
    return out


def ntfs_mft_offset(image: pathlib.Path) -> int:
    """Gives the byte offset of $MFT in a volume."""
    with open(image, "r+b") as f:
        volume = ntfs_damage.NtfsImage(f)
        return volume.place(volume.runs, 0)


def mount_volume(image: pathlib.Path, mount: pathlib.Path, options: str) -> None:
    """Mounts a volume with ntfs-3g for this user."""
    mount.mkdir(exist_ok=True)
    ids = f"uid={os.getuid()},gid={os.getgid()}"
    subprocess.run(["sudo", "ntfs-3g", "-o", f"{ids},{options}", str(image), str(mount)], check=True)


def unmount(mount: pathlib.Path) -> None:
    """Unmounts a volume. umount can fail for a moment while other threads mount volumes, so it tries again."""
    for wait in (0.2, 0.5, 1, 2):
        if subprocess.run(["sudo", "umount", str(mount)], check=False).returncode == 0:
            return
        time.sleep(wait)
    subprocess.run(["sudo", "umount", str(mount)], check=True)


def hashes(image: pathlib.Path, mount: pathlib.Path) -> dict:
    """Mounts a volume read-only and gives the hash of each file by its path."""
    def fail(error: OSError) -> None:
        raise error

    mount_volume(image, mount, "ro")
    try:
        out = {}
        for folder, _, names in os.walk(mount, onerror=fail):
            for name in names:
                path = pathlib.Path(folder) / name
                out[str(path.relative_to(mount))] = hashlib.md5(path.read_bytes()).hexdigest()
        return out
    finally:
        unmount(mount)


def verify_repair(tool: str, image: pathlib.Path, what: str, before: dict) -> list:
    """Repairs a damaged copy and gives what is wrong with it after the repair.

    before: the hash of each file of the volume without damage.
    """
    out = subprocess.run([tool, "repair", str(image), "--yes", "--json"], capture_output=True, check=False)
    if out.returncode not in (0, 4):
        return [f"dc_disc_image repair failed ({out.returncode}): {out.stderr.decode(errors='replace')}"]
    after = check(tool, image)
    bad = [f"{f['level']} {f['code']}: {f['text']}" for f in after["findings"] if f["level"] != "info"]
    for command in (["ntfsresize", "--info", "--force", "--no-progress-bar"], ["ntfsfix", "-n"]):
        got = subprocess.run([*command, str(image)], capture_output=True, text=True, check=False)
        if got.returncode != 0:
            bad.append(f"{command[0]}: {(got.stdout + got.stderr)[-500:]}")
    try:
        files = hashes(image, image.with_suffix(".mnt"))
    except (OSError, subprocess.CalledProcessError) as error:
        return [*bad, f"ntfs-3g cannot read the volume: {error}"]
    # The damage is in one or two files, which can lose their name or their data.
    lost = [path for path, value in before.items() if files.get(path) != value]
    if len(lost) > 2:
        bad.append(f"{len(lost)} files changed: {lost[:5]}")
    return bad


def test_damage(tool: str, work: pathlib.Path, image: pathlib.Path, what: str, before: dict) -> list:
    """Damages a copy of a volume, checks it and repairs it. Gives what is wrong."""
    copy = damaged(work, image, what)
    if copy is None:
        print(f"{image.stem}: no structure for {what}")
        return []
    got = check(tool, copy)
    bad = [] if got["counts"].get(what, 0) else [f"the check did not find it: {sorted(got['counts'])}"]
    bad += verify_repair(tool, copy, what, before)
    copy.unlink()
    return bad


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
        mount_volume(image, mount, "streams_interface=windows")
        try:
            fill(mount)
            if extra == ["-C"]:
                # The compression flag of the folder makes ntfs-3g write compressed files below it.
                subprocess.run(["setfattr", "-n", "system.ntfs_attrib_be", "-v", "0x00000800", str(mount)],
                               check=False, capture_output=True)
                (mount / "compressed.txt").write_bytes(b"more compressible text " * 50000)
        finally:
            unmount(mount)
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
        before = hashes(image, mount)
        kinds = (*ntfs_damage.KINDS, "object-id-stale")
        with concurrent.futures.ThreadPoolExecutor(os.cpu_count()) as pool:
            results = pool.map(lambda what: test_damage(tool, work, image, what, before), kinds)
            for what, bad in zip(kinds, results):
                failures += bool(bad)
                for line in bad:
                    print(f"{name}, {what}: {line}")
        print(f"{name}: {len(kinds)} kinds of damage tried")
        image.unlink()
    if failures:
        print(f"{failures} failures")
        return 1
    print("All volumes agree")
    return 0


if __name__ == "__main__":
    sys.exit(main())
