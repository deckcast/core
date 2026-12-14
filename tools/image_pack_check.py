#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Checks the compressed image and virtual disk readers and writers of dc_fs against other programs, which are
black boxes here.

The script makes a raw disk image of 40 MiB: blocks of text, random blocks and runs of zeros, and a size that is not
a multiple of the block sizes. Then, for each format:

- dc_image_pack writes the image, the other program reads it, and the bytes must be the same. qemu-img also checks
  the structure of each virtual disk ("qemu-img check").
- The other program writes the image, "dc_image_pack unpack" reads it, and the bytes must be the same.

The programs: qemu-img (VHD as "vpc", VHDX, VMDK, VDI and QCOW2), gzip, bzip2, unzip, 7-Zip, and maxcso (CSO 1 and
2, ZSO and DAX) when it is on the PATH. A missing program skips its checks and says so.

Usage: image_pack_check.py DC_IMAGE_PACK WORK_FOLDER
"""

import hashlib
import pathlib
import random
import shutil
import subprocess
import sys


def make_image(path: pathlib.Path, size: int) -> None:
    """Writes the raw image: text, random and zero blocks of 64 KiB, in a fixed pattern."""
    rng = random.Random(2026)
    out = bytearray()
    block = 0
    while len(out) < size:
        kind = block % 7
        if kind in (0, 1):
            out += (b"DeckCast Dub virtual disk test %06d " % block) * (65536 // 37 + 1)
        elif kind in (2, 5):
            out += rng.randbytes(65536)
        else:
            out += bytes(65536)
        block += 1
    path.write_bytes(bytes(out[:size]))


def run(*args: str) -> subprocess.CompletedProcess:
    """Runs a program; a failure stops the script with its output."""
    result = subprocess.run(list(args), capture_output=True, text=True)
    if result.returncode != 0:
        print(f"FAILED: {' '.join(args)}\n{result.stdout}\n{result.stderr}")
        sys.exit(1)
    return result


def digest(path: pathlib.Path, size: int) -> str:
    """Gives the SHA-256 of the first size bytes of a file, with zeros after its end (a disk can be larger)."""
    data = path.read_bytes()
    if len(data) > size and any(data[size:]):
        return "bytes after the end are not zero"
    data = data[:size] + bytes(max(0, size - len(data)))
    return hashlib.sha256(data).hexdigest()


def main() -> int:
    """Runs all checks."""
    if len(sys.argv) != 3:
        print(__doc__)
        return 2
    tool = sys.argv[1]
    work = pathlib.Path(sys.argv[2])
    shutil.rmtree(work, ignore_errors=True)
    work.mkdir(parents=True)
    raw = work / "disk.img"
    size = 40 * 1024 * 1024 + 7 * 512
    make_image(raw, size)
    want = digest(raw, size)
    checks = 0

    def same(path: pathlib.Path, what: str) -> None:
        nonlocal checks
        got = digest(path, size)
        if got != want:
            print(f"FAILED: {what}: the bytes are not the same")
            sys.exit(1)
        checks += 1
        print(f"ok: {what}")

    qemu = shutil.which("qemu-img")
    if qemu:
        disks = [
            ("vhd", "vpc", []), ("vhd", "vpc", ["--fixed"]), ("vhdx", "vhdx", []), ("vmdk", "vmdk", []),
            ("vmdk", "vmdk", ["--compressed"]), ("vmdk", "vmdk", ["--fixed"]), ("vdi", "vdi", []),
            ("vdi", "vdi", ["--fixed"]), ("qcow2", "qcow2", []), ("qcow2", "qcow2", ["--compressed"]),
        ]
        for ours, theirs, flags in disks:
            name = f"ours-{ours}{''.join(flags).replace('--', '-')}.{ours}"
            out = work / name
            run(tool, "pack", ours, str(raw), str(out), *flags)
            if theirs in ("qcow2", "vdi", "vhdx", "vmdk") and "--fixed" not in flags:
                run(qemu, "check", "-f", theirs, str(out))
            back = work / (name + ".raw")
            run(qemu, "convert", "-f", theirs, "-O", "raw", str(out), str(back))
            same(back, f"qemu-img reads the {ours} {' '.join(flags)} of dc_image_pack")
            back.unlink()
        # qemu-img writes each format with its options; dc_image_pack reads it.
        theirs_list = [
            ("vpc", ["-o", "subformat=dynamic"]), ("vpc", ["-o", "subformat=fixed,force_size=on"]),
            ("vhdx", []), ("vhdx", ["-o", "subformat=fixed"]), ("vmdk", ["-o", "subformat=monolithicSparse"]),
            ("vmdk", ["-o", "subformat=streamOptimized"]), ("vmdk", ["-o", "subformat=twoGbMaxExtentSparse"]),
            ("vmdk", ["-o", "subformat=monolithicFlat"]), ("vdi", []), ("vdi", ["-o", "static=on"]),
            ("qcow2", []), ("qcow2", ["-c"]), ("qcow2", ["-o", "compat=0.10"]),
            ("qcow2", ["-o", "extended_l2=on,cluster_size=128k"]), ("qcow", []),
        ]
        for i, (fmt, opts) in enumerate(theirs_list):
            out = work / f"theirs-{i}.{fmt}"
            run(qemu, "convert", "-f", "raw", "-O", fmt, *opts, str(raw), str(out))
            back = work / f"theirs-{i}.raw"
            run(tool, "unpack", str(out), str(back))
            same(back, f"dc_image_pack reads qemu-img {fmt} {' '.join(opts)}")
            back.unlink()
        # A differencing chain: a QCOW2 overlay on our VHD, and a VHDX overlay of qemu-img on its VHDX.
        base = work / "base.vhdx"
        run(tool, "pack", "vhdx", str(raw), str(base))
        overlay = work / "overlay.qcow2"
        run(qemu, "create", "-f", "qcow2", "-b", base.name, "-F", "vhdx", str(overlay))
        back = work / "overlay.raw"
        run(tool, "unpack", str(overlay), str(back))
        same(back, "dc_image_pack reads a QCOW2 overlay on its own VHDX")
        back.unlink()
        vbase = work / "base.vmdk"
        run(tool, "pack", "vmdk", str(raw), str(vbase))
        delta = work / "delta.vmdk"
        run(qemu, "create", "-f", "vmdk", "-b", vbase.name, "-F", "vmdk", str(delta))
        run(tool, "unpack", str(delta), str(back))
        same(back, "dc_image_pack reads a VMDK delta of qemu-img on its own VMDK")
    else:
        print("skipped: qemu-img is not on the PATH")

    for prog, fmt, read_args in (("gzip", "gz", ["-dc"]), ("bzip2", "bz2", ["-dc"])):
        exe = shutil.which(prog)
        if not exe:
            print(f"skipped: {prog} is not on the PATH")
            continue
        out = work / f"ours.{fmt}"
        run(tool, "pack", fmt, str(raw), str(out))
        back = work / f"ours-{fmt}.raw"
        back.write_bytes(run_bytes([exe, *read_args, str(out)]))
        same(back, f"{prog} reads the {fmt} of dc_image_pack")
        theirs = work / f"theirs.{fmt}"
        theirs.write_bytes(run_bytes([exe, "-c", str(raw)]))
        run(tool, "unpack", str(theirs), str(back))
        same(back, f"dc_image_pack reads the {fmt} of {prog}")
    pbzip = shutil.which("pbzip2")
    if pbzip:
        theirs = work / "theirs-parallel.bz2"
        theirs.write_bytes(run_bytes([pbzip, "-c", "-b5", str(raw)]))
        back = work / "pbzip.raw"
        run(tool, "unpack", str(theirs), str(back))
        same(back, "dc_image_pack reads the bz2 streams of pbzip2")

    seven = shutil.which("7z") or shutil.which("7za")
    unzip = shutil.which("unzip")
    out = work / "ours.zip"
    run(tool, "pack", "zip", str(raw), str(out))
    if unzip:
        back = work / "unzip"
        run(unzip, "-o", "-q", str(out), "-d", str(back))
        same(back / raw.name, "unzip reads the zip of dc_image_pack")
    if seven:
        run(seven, "t", str(out))
        theirs = work / "theirs.zip"
        run(seven, "a", "-tzip", "-mx=5", str(theirs), str(raw))
        back = work / "zip.raw"
        run(tool, "unpack", str(theirs), str(back))
        same(back, "dc_image_pack reads the zip of 7-Zip")
        theirs64 = work / "theirs-bzip2.zip"
        run(seven, "a", "-tzip", "-mm=BZip2", str(theirs64), str(raw))
        run(tool, "unpack", str(theirs64), str(back))
        same(back, "dc_image_pack reads the bzip2 zip of 7-Zip")
        gz7 = work / "theirs7.gz"
        run(seven, "a", "-tgzip", str(gz7), str(raw))
        run(tool, "unpack", str(gz7), str(back))
        same(back, "dc_image_pack reads the gz of 7-Zip")
    else:
        print("skipped: 7-Zip is not on the PATH")

    maxcso = shutil.which("maxcso")
    if maxcso:
        # maxcso reads 2048-byte sectors: the image is cut to a multiple of 2048 for these checks.
        iso = work / "disk.iso"
        iso_size = size // 2048 * 2048
        iso.write_bytes(raw.read_bytes()[:iso_size])
        iso_want = hashlib.sha256(iso.read_bytes()).hexdigest()

        def same_iso(path: pathlib.Path, what: str) -> None:
            nonlocal checks
            if hashlib.sha256(path.read_bytes()[:iso_size]).hexdigest() != iso_want:
                print(f"FAILED: {what}: the bytes are not the same")
                sys.exit(1)
            checks += 1
            print(f"ok: {what}")

        for ours, flags, ext in (("cso", [], "cso"), ("cso", ["--cso2"], "cso"), ("zso", [], "zso"),
                                 ("dax", [], "dax")):
            out = work / f"ours{''.join(flags)}.{ext}"
            run(tool, "pack", ours, str(iso), str(out), *flags)
            back = work / f"ours{''.join(flags)}-{ext}.iso"
            run(maxcso, "--decompress", str(out), "-o", str(back))
            same_iso(back, f"maxcso reads the {ours} {' '.join(flags)} of dc_image_pack")
        for fmt in ("cso1", "cso2", "zso", "dax"):
            out = work / f"theirs-{fmt}.{fmt[:3]}"
            run(maxcso, f"--format={fmt}", str(iso), "-o", str(out))
            back = work / f"theirs-{fmt}.iso"
            run(tool, "unpack", str(out), str(back))
            same_iso(back, f"dc_image_pack reads the {fmt} of maxcso")
    else:
        print("skipped: maxcso is not on the PATH")

    print(f"{checks} checks passed")
    return 0


def run_bytes(args: list) -> bytes:
    """Runs a program and gives its standard output as bytes; a failure stops the script."""
    result = subprocess.run(args, capture_output=True)
    if result.returncode != 0:
        print(f"FAILED: {' '.join(args)}\n{result.stderr.decode(errors='replace')}")
        sys.exit(1)
    return result.stdout


if __name__ == "__main__":
    sys.exit(main())
