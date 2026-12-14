#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Checks the CHM reader against chmcmd (Free Pascal) and 7-Zip, black boxes here.

chmcmd compiles HTML Help projects into CHM files with LZX compression: text
pages, a large text file of many reset intervals, random data that does not
compress, empty files, and a project of 2000 files (many directory chunks and
index chunks). "dc_disc_image archive-files" lists each CHM file. Its files must
be the same as the files that "7z x" extracts from the CHM file (the same paths,
sizes and hashes, the system files of chmcmd too), and the project files must
have the data of their sources. Its first line must give "CHM" and "LZX".

Usage: chm_check.py DC_DISC_IMAGE WORK_FOLDER
"""

import pathlib
import random
import shutil
import subprocess
import sys

WORDS = ["disc ", "track ", "sector ", "help ", "<p>", "</p>\n", "index ", "page ", "topic ", "window "]


def fnv1a(data: bytes) -> str:
    """Gives the FNV-1a 64-bit hash of data as 16 hexadecimal digits."""
    h = 0xCBF29CE484222325
    for b in data:
        h = ((h ^ b) * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
    return f"{h:016x}"


def text(rng: random.Random, size: int) -> bytes:
    """Gives text of words, with some random bytes."""
    out = bytearray()
    while len(out) < size:
        if rng.randrange(8) == 0:
            out.append(rng.randrange(256))
        else:
            out += WORDS[rng.randrange(len(WORDS))].encode()
    return bytes(out[:size])


def project_files(name: str) -> dict[str, bytes]:
    """Gives the files of a project, by their paths."""
    rng = random.Random(name)
    files: dict[str, bytes] = {"index.html": b"<html><body><h1>Start</h1></body></html>\n"}
    if name == "text":
        files["pages/one.html"] = text(rng, 20000)
        files["pages/two.html"] = text(rng, 100001)
        files["pages/deep/three.html"] = text(rng, 777)
        files["big.txt"] = text(rng, 3_000_000)
    elif name == "binary":
        files["random.bin"] = rng.randbytes(400_000)
        files["mixed.bin"] = b"".join(rng.randbytes(5000) + text(rng, 5000) for _ in range(40))
        files["zeros.bin"] = bytes(250_000)
        files["empty.txt"] = b""
    elif name == "many":
        for i in range(2000):
            files[f"topics/topic {i:05d}.html"] = text(rng, rng.randrange(0, 4000))
    return files


def make_chm(work: pathlib.Path, name: str, files: dict[str, bytes]) -> pathlib.Path:
    """Writes the project and compiles it with chmcmd."""
    src = work / name
    for path, data in files.items():
        (src / path).parent.mkdir(parents=True, exist_ok=True)
        (src / path).write_bytes(data)
    lines = ["[OPTIONS]", f"Compiled file={name}.chm", "Default topic=index.html", f"Title={name}", "", "[FILES]"]
    lines += list(files)
    (src / f"{name}.hhp").write_text("\n".join(lines) + "\n")
    subprocess.run(["chmcmd", "--no-html-scan", f"{name}.hhp"], cwd=src, capture_output=True, check=True)
    return src / f"{name}.chm"


def seven_zip_lines(work: pathlib.Path, chm: pathlib.Path) -> set[str]:
    """Extracts the CHM file with 7-Zip and gives a line for each file."""
    out = work / (chm.stem + "-7z")
    shutil.rmtree(out, ignore_errors=True)
    subprocess.run(["7z", "x", "-y", f"-o{out}", str(chm)], capture_output=True, check=True)
    lines = set()
    for path in out.rglob("*"):
        if path.is_file():
            data = path.read_bytes()
            lines.add(f"/{path.relative_to(out).as_posix()}\tf\t{len(data)}\t{fnv1a(data)}")
    return lines


def main() -> int:
    """Compiles each project, lists it with dc_disc_image and compares it with 7-Zip and the sources."""
    if len(sys.argv) != 3:
        print(__doc__)
        return 2
    tool = sys.argv[1]
    work = pathlib.Path(sys.argv[2])
    shutil.rmtree(work, ignore_errors=True)
    work.mkdir(parents=True)
    ok = True
    for name in ["text", "binary", "many"]:
        files = project_files(name)
        chm = make_chm(work, name, files)
        out = subprocess.run([tool, "archive-files", str(chm)], capture_output=True, check=False)
        if out.returncode != 0:
            print(f"{name}: dc_disc_image failed: {out.stderr.decode(errors='replace').strip()}")
            ok = False
            continue
        lines = [line for line in out.stdout.decode("utf-8").split("\n") if line]
        got = {line for line in lines[1:] if "\tf\t" in line}
        expected = seven_zip_lines(work, chm)
        sources = {f"/{path}\tf\t{len(data)}\t{fnv1a(data)}" for path, data in files.items()}
        if lines[0] != "CHM\tLZX" or got != expected or not sources <= got:
            print(f"{name}: DIFFERENT (first line {lines[0]!r})")
            for line in sorted(expected - got)[:20]:
                print(f"  missing: {line}")
            for line in sorted(got - expected)[:20]:
                print(f"  extra:   {line}")
            for line in sorted(sources - got)[:20]:
                print(f"  source:  {line}")
            ok = False
            continue
        print(f"{name}: OK ({len(got)} files, {chm.stat().st_size} bytes)")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
