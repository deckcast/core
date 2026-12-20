#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Checks the D64 reader and writer against c1541 of VICE, which is a black box here.

c1541 formats two disks. The first gets PRG, SEQ and USR files of different sizes (files of exactly one and two
sectors too), and c1541 deletes one file. The second gets 30 files, so that the directory takes four sectors. Then "dc_disc_image d64-files" must give the
disk name and each file with its size and hash, in the order of the directory.

For the writer, "dc_disc_image d64-make" makes a disk with PRG, SEQ and USR files. c1541 must read each file with the
same bytes, and its "validate" command (which builds the BAM again from the files) must not change the image.

Usage: d64_check.py DC_DISC_IMAGE WORK_FOLDER
"""

import pathlib
import random
import shutil
import subprocess
import sys


def fnv1a(data: bytes) -> str:
    """Gives the FNV-1a 64-bit hash of data as 16 hexadecimal digits."""
    h = 0xCBF29CE484222325
    for b in data:
        h = ((h ^ b) * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
    return f"{h:016x}"


def check(tool: str, work: pathlib.Path, label: str, files: list[tuple[str, str, bytes]]) -> bool:
    """Writes one disk with c1541 and compares the lines of dc_disc_image. Gives True when they agree."""
    disk = work / f"{label.replace(' ', '_').lower()}.d64"
    args = ["c1541", "-format", f"{label},AB", "d64", str(disk)]
    for name, t, data in files:
        src = work / f"{name}.bin"
        src.write_bytes(data)
        args += ["-write", str(src), f"{name.lower()},{t}"]
    args += ["-delete", "gone"]
    subprocess.run(args, check=True, stdout=subprocess.DEVNULL)
    ext = {"p": "prg", "s": "seq", "u": "usr"}
    want = [f"D64\t35\t{label}"]
    for name, t, data in files:
        if name != "GONE":
            want.append(f"/{name}.{ext[t]}\tf\t{len(data)}\t{fnv1a(data)}")
    got = subprocess.run([tool, "d64-files", str(disk)], check=True, capture_output=True, text=True).stdout
    got_lines = got.strip().splitlines()
    if got_lines != want:
        print(f"{disk.name}: the lines do not agree")
        print("want:\n" + "\n".join(want))
        print("got:\n" + "\n".join(got_lines))
        return False
    print(f"OK: {disk.name}, {len(want) - 1} files")
    return True


def check_writer(tool: str, work: pathlib.Path, files: list[tuple[str, str, bytes]]) -> bool:
    """Makes a disk with dc_disc_image and checks it with c1541. Gives True when they agree."""
    disk = work / "made.d64"
    args = [tool, "d64-make", str(disk), "MADE DISK", "XY"]
    for name, t, data in files:
        src = work / f"made_{name}.bin"
        src.write_bytes(data)
        args += [name, t, str(src)]
    subprocess.run(args, check=True)
    before = disk.read_bytes()
    subprocess.run(["c1541", "-attach", str(disk), "-validate"], check=True, stdout=subprocess.DEVNULL)
    if disk.read_bytes() != before:
        print("made.d64: c1541 validate changed the BAM")
        return False
    ok = True
    for name, t, data in files:
        out = work / f"read_{name}.bin"
        subprocess.run(["c1541", "-attach", str(disk), "-read", f"{name.lower()},{t}", str(out)], check=True,
                       stdout=subprocess.DEVNULL)
        if out.read_bytes() != data:
            print(f"made.d64: c1541 reads other bytes for {name}")
            ok = False
    if ok:
        print(f"OK: made.d64, {len(files)} files")
    return ok


def main() -> int:
    """Checks the two disks."""
    tool, work = sys.argv[1], pathlib.Path(sys.argv[2])
    shutil.rmtree(work, ignore_errors=True)
    work.mkdir(parents=True)
    rng = random.Random(1541)
    files = [
        ("GAME", "p", rng.randbytes(30000)),
        ("NOTES", "s", b"HELLO 1541\r" * 30),
        ("ONE", "p", rng.randbytes(254)),
        ("TWO", "u", rng.randbytes(508)),
        ("GONE", "p", rng.randbytes(2000)),
        ("LAST", "s", rng.randbytes(77)),
    ]
    ok = check(tool, work, "TEST DISK", files)
    many = [(f"FILE{i:02d}", "p", rng.randbytes(rng.randint(1, 3000))) for i in range(30)]
    ok = check(tool, work, "MANY FILES", many) and ok
    made = [(name, t, data) for name, t, data in files if name != "GONE"] + many[:20]
    ok = check_writer(tool, work, made) and ok
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
