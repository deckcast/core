#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Checks the compound file reader against wixl (msitools) and 7-Zip, which are black boxes here.

wixl makes Windows Installer packages of a small and of a large set of files,
with an embedded cabinet. 7-Zip lists and extracts the streams of each package
as a compound file ("-tCompound"). "dc_disc_image archive-files" must list the
same streams, with the same names, sizes and hashes, and its first line must
give "Windows Installer". The cabinet of each package must also list the
source files (the CAB reader of libarchive).

Usage: msi_check.py DC_DISC_IMAGE WORK_FOLDER
"""

import pathlib
import random
import shutil
import subprocess
import sys

WXS = """<?xml version="1.0" encoding="utf-8"?>
<Wix xmlns="http://schemas.microsoft.com/wix/2006/wi">
  <Product Id="*" Name="DC Test" Language="1033" Version="1.0.0" Manufacturer="DeckCast"
           UpgradeCode="12345678-1234-1234-1234-123456789012">
    <Package InstallerVersion="200" Compressed="yes" />
    <Media Id="1" Cabinet="data.cab" EmbedCab="yes" />
    <Directory Id="TARGETDIR" Name="SourceDir">
      <Directory Id="ProgramFilesFolder">
        <Directory Id="INSTALLDIR" Name="DC Test">
          <Component Id="Main" Guid="11111111-2222-3333-4444-555555555555">
{files}
          </Component>
        </Directory>
      </Directory>
    </Directory>
    <Feature Id="F" Level="1"><ComponentRef Id="Main" /></Feature>
  </Product>
</Wix>
"""


def fnv1a(data: bytes) -> str:
    """Gives the FNV-1a 64-bit hash of data as 16 hexadecimal digits."""
    h = 0xCBF29CE484222325
    for b in data:
        h = ((h ^ b) * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
    return f"{h:016x}"


def make_package(work: pathlib.Path, name: str, sizes: list[int]) -> tuple[pathlib.Path, set[str]]:
    """Writes source files of the sizes, makes a package of them with wixl, and gives the package and the lines of
    the source files."""
    src = work / f"{name}-src"
    src.mkdir(parents=True)
    rng = random.Random(name)
    lines = set()
    files = []
    for i, size in enumerate(sizes):
        data = rng.randbytes(size)
        path = src / f"file{i}.bin"
        path.write_bytes(data)
        files.append(f'            <File Id="f{i}" Source="{path}" />')
        lines.add(f"/f{i}\tf\t{size}\t{fnv1a(data)}")
    wxs = work / f"{name}.wxs"
    wxs.write_text(WXS.replace("{files}", "\n".join(files)), encoding="utf-8")
    package = work / f"{name}.msi"
    subprocess.run(["wixl", "-o", str(package), str(wxs)], check=True)
    return package, lines


def seven_zip_lines(package: pathlib.Path, out: pathlib.Path) -> set[str]:
    """Extracts the streams of a package with 7-Zip and gives their lines."""
    subprocess.run(["7z", "x", "-y", "-tCompound", f"-o{out}", str(package)], check=True, capture_output=True)
    lines = set()
    for path in sorted(out.rglob("*")):
        if path.is_file():
            data = path.read_bytes()
            lines.add(f"/{path.relative_to(out).as_posix()}\tf\t{len(data)}\t{fnv1a(data)}")
    return lines


def listing(tool: str, file: pathlib.Path) -> tuple[str, set[str]] | None:
    """Lists a file with dc_disc_image archive-files, and gives its first line and its other lines."""
    out = subprocess.run([tool, "archive-files", str(file)], capture_output=True, check=False)
    if out.returncode != 0:
        print(f"{file.name}: dc_disc_image failed: {out.stderr.decode(errors='replace')}")
        return None
    text = out.stdout.decode("utf-8").splitlines()
    return text[0], set(text[1:])


def compare(label: str, got: set[str], expected: set[str]) -> bool:
    """Prints the lines that differ and tells if there are none."""
    if got == expected:
        print(f"{label}: {len(got)} entries agree")
        return True
    for line in sorted(expected - got):
        print(f"{label}: missing {line}")
    for line in sorted(got - expected):
        print(f"{label}: extra {line}")
    return False


def main() -> int:
    """Makes the packages, lists them with both tools and compares the lists."""
    if len(sys.argv) != 3:
        print(__doc__)
        return 2
    tool, work = sys.argv[1], pathlib.Path(sys.argv[2])
    if work.exists():
        shutil.rmtree(work)
    work.mkdir(parents=True)
    failures = 0
    # A small package keeps most streams in the mini stream. A large one needs more than 109 FAT sectors, so its FAT
    # list goes on in DIFAT sectors.
    for name, sizes in (("small", [0, 6, 300, 5000]), ("large", [70000, 8 << 20, 123457, 4095, 4096])):
        package, sources = make_package(work, name, sizes)
        expected = seven_zip_lines(package, work / f"{name}-7z")
        got = listing(tool, package)
        if got is None:
            failures += 1
            continue
        head, lines = got
        if head != "Windows Installer\t":
            print(f"{name}: first line {head!r}")
            failures += 1
        failures += 0 if compare(f"{name}.msi", lines, expected) else 1
        cabinet = listing(tool, work / f"{name}-7z" / "data.cab")
        if cabinet is None or not compare(f"{name} data.cab", cabinet[1], sources):
            failures += 1
    if failures:
        print(f"{failures} checks failed")
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
