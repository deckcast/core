#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Checks the EWF reader and writers of dc_fs against libewf, which is a black box here.

The script uses two builds of libewf: the ewf-tools package of the system
(ewfacquire, ewfverify) and the pyewf module of the libewf-python package
(a newer libewf that also reads Ex01 and L01). It does not read the source of
libewf.

1. ewfacquire writes a source file as E01 images (no compression, fast and
   best compression, small segment files, 2048-byte sectors and large chunks).
   "dc_ewf export" must give back the source, and "dc_ewf verify" must agree
   with the stored digests.
2. "dc_ewf write" writes the source as E01 and Ex01 images (one segment and
   many segments). ewfverify must accept the E01 images, and pyewf must read
   each image with the same media data and the same case number.
3. "dc_ewf logical" writes a folder tree as an L01 image. pyewf must list the
   same files and folders, with the same data.

Usage: ewf_check.py DC_EWF WORK_FOLDER
"""

import hashlib
import pathlib
import random
import shutil
import subprocess
import sys

import pyewf


def run(*args: str) -> str:
    """Runs a program and gives its output; a failure stops the check."""
    result = subprocess.run(list(args), capture_output=True, text=True)
    if result.returncode != 0:
        sys.exit(f"{' '.join(args)} failed ({result.returncode}):\n{result.stdout}\n{result.stderr}")
    return result.stdout


def make_source(path: pathlib.Path) -> None:
    """Writes 5 MiB of random data, zeros and a repeated pattern (all three compress differently), and 3 sectors of
    2048 bytes more, so that the last chunk is not full."""
    rng = random.Random(2026)
    data = rng.randbytes(2 << 20) + bytes(2 << 20) + b"DeckCast" * (1 << 17) + rng.randbytes(2048 * 3)
    path.write_bytes(data)


def pyewf_media(first: pathlib.Path) -> tuple[bytes, dict]:
    """Reads all media data of an image with pyewf and gives it with the header values."""
    handle = pyewf.handle()
    handle.open(pyewf.glob(str(first)))
    data = handle.read(handle.get_media_size())
    values = handle.get_header_values()
    handle.close()
    return data, values


def check_libewf_images(tool: str, work: pathlib.Path, source: pathlib.Path) -> None:
    """Step 1: images that ewfacquire writes, read by dc_ewf."""
    cases = {
        "none": ["-c", "none"],
        "fast": ["-c", "fast", "-d", "sha1"],
        "best": ["-c", "best", "-b", "256"],
        "segments": ["-c", "fast", "-S", str(1 << 20)],
        "optical": ["-c", "fast", "-m", "optical", "-P", "2048", "-b", "16"],
    }
    for name, options in cases.items():
        target = work / f"acq-{name}"
        run("ewfacquire", "-u", "-q", "-t", str(target), "-f", "encase6", "-C", f"case-{name}", *options, str(source))
        first = target.with_suffix(".E01")
        out = work / f"acq-{name}.raw"
        run(tool, "export", str(first), str(out))
        if out.read_bytes() != source.read_bytes():
            sys.exit(f"dc_ewf export of the {name} image does not give the source")
        verify = run(tool, "verify", str(first))
        if "agrees" not in verify:
            sys.exit(f"dc_ewf verify of the {name} image found no stored digest:\n{verify}")
        info = run(tool, "info", str(first))
        if f"Case number: case-{name}" not in info:
            sys.exit(f"dc_ewf info of the {name} image does not give the case number:\n{info}")
        print(f"ewfacquire {name}: read back")


def check_dc_images(tool: str, work: pathlib.Path, source: pathlib.Path) -> None:
    """Step 2: images that dc_ewf writes, read by ewfverify and pyewf."""
    expected = source.read_bytes()
    cases = {
        "e01": ([], ".E01"),
        "e01-none": (["--compression", "none"], ".E01"),
        "e01-segments": (["--segment", str(1 << 20), "--compression", "best"], ".E01"),
        "ex01": (["--v2"], ".Ex01"),
        "ex01-segments": (["--v2", "--segment", str(1 << 20), "--compression", "none"], ".Ex01"),
        "e01-2048": (["--block", "2048", "--chunk", "65536"], ".E01"),
    }
    for name, (options, ext) in cases.items():
        first = work / f"dc-{name}{ext}"
        files = run(tool, "write", str(source), str(first), "--case", f"case-{name}", *options).split()
        if ext == ".E01":
            out = run("ewfverify", "-q", str(first))
            if "SUCCESS" not in out:
                sys.exit(f"ewfverify refused the {name} image:\n{out}")
        data, values = pyewf_media(first)
        if data != expected:
            sys.exit(f"pyewf does not read the source from the {name} image")
        if values.get("case_number") != f"case-{name}":
            sys.exit(f"pyewf does not read the case number of the {name} image: {values}")
        print(f"dc_ewf {name}: {len(files)} segment files, read back by libewf")


def make_tree(root: pathlib.Path) -> None:
    """Makes a folder tree with nested folders, an empty folder, an empty file and files across chunks."""
    rng = random.Random(1999)
    (root / "Evidence" / "Mail" / "2026").mkdir(parents=True)
    (root / "Evidence" / "Empty").mkdir()
    (root / "Evidence" / "notes.txt").write_text("Seized on Monday.\n")
    (root / "Evidence" / "zero.bin").write_bytes(b"")
    (root / "Evidence" / "Mail" / "big.dat").write_bytes(rng.randbytes(300_000))
    for i in range(40):
        (root / "Evidence" / "Mail" / "2026" / f"message {i:02d}.eml").write_bytes(rng.randbytes(rng.randrange(1, 9000)))


def tree_of(root: pathlib.Path) -> dict:
    """Gives each path below a folder with the MD5 of its data (no data for a folder)."""
    out = {}
    for path in sorted(root.rglob("*")):
        rel = "/" + path.relative_to(root.parent).as_posix()
        out[rel] = hashlib.md5(b"" if path.is_dir() else path.read_bytes()).hexdigest()
    out["/" + root.name] = hashlib.md5(b"").hexdigest()
    return out


def check_logical(tool: str, work: pathlib.Path) -> None:
    """Step 3: an L01 image that dc_ewf writes, read by pyewf."""
    src = work / "tree"
    make_tree(src)
    folder = src / "Evidence"
    first = work / "evidence.L01"
    run(tool, "logical", str(folder), str(first))
    handle = pyewf.handle()
    handle.open(pyewf.glob(str(first)))
    found = {}

    def walk(entry, prefix: str) -> None:
        for i in range(entry.get_number_of_sub_file_entries()):
            sub = entry.get_sub_file_entry(i)
            path = f"{prefix}/{sub.get_name()}"
            size = sub.get_size()
            digest = hashlib.md5(sub.read(size) if size else b"").hexdigest()
            try:
                stored = sub.get_hash_value_md5()
            except OSError:
                stored = None  # A folder or an empty file has no digest.
            if size and (stored is None or stored.lower() != digest):
                sys.exit(f"pyewf gives no stored MD5 of {path}, or one that does not agree with its data")
            found[path] = digest
            walk(sub, path)

    walk(handle.get_root_file_entry(), "")
    handle.close()
    expected = tree_of(folder)
    if found != expected:
        missing = sorted(set(expected.items()) ^ set(found.items()))
        sys.exit(f"pyewf does not list the same tree from the L01 image: {missing[:10]}")
    out = run(tool, "verify", str(first))
    print(f"dc_ewf logical: {len(found)} entries, read back by libewf; {out.strip()}")


def main() -> None:
    """Runs the three steps."""
    tool, work = sys.argv[1], pathlib.Path(sys.argv[2])
    shutil.rmtree(work, ignore_errors=True)
    work.mkdir(parents=True)
    source = work / "source.bin"
    make_source(source)
    check_libewf_images(tool, work, source)
    check_dc_images(tool, work, source)
    check_logical(tool, work)
    print("EWF check: all images agree")


if __name__ == "__main__":
    main()
