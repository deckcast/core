#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Checks the FAT12 floppy image editor against fsck.fat and mtools, which are black boxes here.

For each floppy format of the core table, "dc_disc_image floppy-edit" makes an
image with a label, folders, files with short, long and non-ASCII names, a
subfolder that needs more than one cluster, then deletes, renames and
replaces some of them. fsck.fat must find no error, and mtools must list the
same tree (mdir), give the same bytes for each file (mtype) and the same label
(mlabel). Then mkfs.fat and mcopy make a 1.44 MB image, the editor changes it,
and fsck.fat and mtools check it again.

Usage: floppy_edit_check.py DC_DISC_IMAGE WORK_FOLDER
"""

import os
import pathlib
import random
import shutil
import subprocess
import sys

# The name and the size of each floppy format of core.
FORMATS = [
    ("160 KB", 163840), ("180 KB", 184320), ("200 KB", 204800), ("205 KB", 209920), ("320 KB", 327680),
    ("360 KB", 368640), ("400 KB", 409600), ("410 KB", 419840), ("720 KB", 737280), ("800 KB", 819200),
    ("820 KB", 839680), ("1.2 MB", 1228800), ("1.44 MB", 1474560), ("1.48 MB", 1511424), ("1.6 MB", 1638400),
    ("1.64 MB", 1679360), ("DMF 1.68 MB", 1720320), ("DMF 1.68 MB (1 KB clusters)", 1720320), ("1.68 MB", 1720320),
    ("1.72 MB", 1763328), ("2.88 MB", 2949120),
]


def run(args: list[str], env: dict[str, str] | None = None) -> subprocess.CompletedProcess:
    """Runs a program and gives its result, with the output as text."""
    return subprocess.run(args, capture_output=True, text=True, env=env, check=False)


def mtools_env(image: pathlib.Path) -> dict[str, str]:
    """Gives the environment for mtools: no geometry check and drive X: on the image."""
    env = dict(os.environ)
    env["MTOOLS_SKIP_CHECK"] = "1"
    env["LC_ALL"] = "C.UTF-8"
    env["MTOOLSRC"] = str(image.with_suffix(".mtoolsrc"))
    image.with_suffix(".mtoolsrc").write_text(f'drive x: file="{image}"\nmtools_skip_check=1\n')
    return env


def expected_tree(source: pathlib.Path) -> dict[str, bytes | None]:
    """Gives each path below source with its bytes (None for a folder)."""
    out: dict[str, bytes | None] = {}
    for path in sorted(source.rglob("*")):
        rel = "/" + path.relative_to(source).as_posix()
        out[rel] = None if path.is_dir() else path.read_bytes()
    return out


def mtools_tree(image: pathlib.Path) -> dict[str, bytes | None]:
    """Lists the image with mdir and reads each file with mtype."""
    env = mtools_env(image)
    listing = run(["mdir", "-/", "-b", "x:"], env)
    if listing.returncode != 0:
        raise RuntimeError(f"mdir failed: {listing.stderr}")
    out: dict[str, bytes | None] = {}
    for line in listing.stdout.splitlines():
        if not line.upper().startswith("X:/"):
            continue
        path = line[2:]
        if path.endswith("/"):
            out[path.rstrip("/")] = None
            continue
        data = subprocess.run(["mtype", f"x:{path}"], capture_output=True, env=env, check=False)
        if data.returncode != 0:
            # mdir -b lists folders without a slash in some versions: try it as a folder.
            out[path] = None
            continue
        out[path] = data.stdout
    # mdir -/ -b lists the files of the folders, so a folder is the parent of a listed path.
    for path in list(out):
        parent = path.rsplit("/", 1)[0]
        while parent:
            out.setdefault(parent, None)
            parent = parent.rsplit("/", 1)[0]
    return out


def mtools_label(image: pathlib.Path) -> str:
    """Gives the label that mlabel shows."""
    result = run(["mlabel", "-s", "x:"], mtools_env(image))
    text = result.stdout.strip()
    prefix = "Volume label is "
    return text[len(prefix):].strip() if text.startswith(prefix) else ""


def fsck(image: pathlib.Path) -> str:
    """Runs fsck.fat without changes and gives its output when it finds a problem, else an empty text."""
    result = run(["fsck.fat", "-n", "-v", str(image)])
    if result.returncode != 0:
        return result.stdout + result.stderr
    return ""


def build_source(source: pathlib.Path, bytes_: int) -> list[str]:
    """Makes the files of a scenario and gives the script lines that put them on the image."""
    rng = random.Random(bytes_)
    small = bytes_ <= 368640
    lines = []
    files = {
        "README.TXT": rng.randbytes(300),
        "lower case.txt": rng.randbytes(1500),
        "Grüße.txt": rng.randbytes(42),
        "empty.bin": b"",
        "Samples/Drums/Kick drum with a long name.raw": rng.randbytes(9000 if small else 40000),
        "Samples/old.bin": rng.randbytes(2000),
        "Samples/rename me.txt": rng.randbytes(77),
        "GONE/a.bin": rng.randbytes(600),
    }
    for name in sorted({str(pathlib.PurePosixPath(n).parent) for n in files if "/" in n}):
        lines.append(f"mkdir\t{name}")
    for name, data in files.items():
        disk = source.parent / "files" / name
        disk.parent.mkdir(parents=True, exist_ok=True)
        disk.write_bytes(data)
        lines.append(f"add\t{name}\t{disk}")
    # A subfolder with more entries than one cluster holds.
    for i in range(40):
        data = rng.randbytes(rng.randrange(0, 300))
        disk = source.parent / "files" / f"many-{i}"
        disk.write_bytes(data)
        lines.append(f"add\tMany/item number {i:02d}.dat\t{disk}")
        files[f"Many/item number {i:02d}.dat"] = data
    lines.insert(0, "mkdir\tMany")
    # Changes after the first writes.
    lines.append("rm\tGONE")
    lines.append("rm\tSamples/old.bin")
    lines.append("mv\tSamples/rename me.txt\tRenamed with a longer name.txt")
    replaced = rng.randbytes(2500)
    disk = source.parent / "files" / "replaced"
    disk.write_bytes(replaced)
    lines.append(f"rm\tREADME.TXT")
    lines.append(f"add\tREADME.TXT\t{disk}")
    lines.append("label\tEdited Disk")
    files.pop("GONE/a.bin")
    files.pop("Samples/old.bin")
    files["Samples/Renamed with a longer name.txt"] = files.pop("Samples/rename me.txt")
    files["README.TXT"] = replaced
    for name, data in files.items():
        target = source / name
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(data)
    return lines


def check(tool: str, image: pathlib.Path, source: pathlib.Path, script_lines: list[str], label: str) -> list[str]:
    """Runs the script on the image and compares the result with the source tree. Gives the problems."""
    script = image.with_suffix(".script")
    script.write_text("\n".join(script_lines) + "\n", encoding="utf-8")
    edit = run([tool, "floppy-edit", str(image), str(script)])
    if edit.returncode != 0:
        return [f"floppy-edit failed: {edit.stderr.strip()}"]
    problems = []
    if report := fsck(image):
        problems.append(f"fsck.fat: {report.strip()}")
    want = expected_tree(source)
    got = mtools_tree(image)
    if want != got:
        for path in sorted(set(want) | set(got)):
            if want.get(path, b"?") != got.get(path, b"?"):
                problems.append(f"mtools differs at {path}")
    if (shown := mtools_label(image)) != label:
        problems.append(f"mlabel gives {shown!r}, expected {label!r}")
    return problems


def main() -> int:
    """Runs the scenarios and prints OK or the problems for each one."""
    tool, work = sys.argv[1], pathlib.Path(sys.argv[2])
    shutil.rmtree(work, ignore_errors=True)
    work.mkdir(parents=True)
    failed = False
    for name, size in FORMATS:
        case = work / name.replace(" ", "_")
        source = case / "tree"
        source.mkdir(parents=True)
        lines = build_source(source, size)
        image = case / "disk.img"
        problems = check(tool, image, source, [f"new\t{name}\tFIRST"] + lines, "EDITED DISK")
        print(f"{name}: {'OK' if not problems else 'FAIL'}")
        for p in problems:
            print("  " + p)
        failed |= bool(problems)
    # An image that mkfs.fat made and mcopy filled.
    case = work / "mkfs"
    source = case / "tree"
    source.mkdir(parents=True)
    lines = build_source(source, 1474560)
    image = case / "disk.img"
    made = run(["mkfs.fat", "-C", "-n", "MKFS", str(image), "1440"])
    pre = case / "pre.bin"
    pre.write_bytes(random.Random(7).randbytes(5000))
    copied = run(["mcopy", "-i", str(image), str(pre), "::/PRE.BIN"], mtools_env(image))
    if made.returncode != 0 or copied.returncode != 0:
        print(f"mkfs: FAIL\n  mkfs.fat or mcopy failed: {made.stderr} {copied.stderr}")
        return 1
    (source / "PRE.BIN").write_bytes(pre.read_bytes())
    problems = check(tool, image, source, lines, "EDITED DISK")
    print(f"mkfs: {'OK' if not problems else 'FAIL'}")
    for p in problems:
        print("  " + p)
    failed |= bool(problems)
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
