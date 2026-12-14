#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Checks the partition table reader against sfdisk, which is a black box here.

sfdisk (util-linux) writes disk images with an MBR (primary, extended and
logical partitions) and with a GPT (type GUIDs and names). "sfdisk --json"
gives the partitions as sfdisk reads them, and "dc_disc_image partitions"
must give the same numbers, starts, sizes, types and names. The extended
partition itself is not a partition that dc_fs gives. The script also damages
the primary GPT header (dc_fs must read the backup table) and checks that a
FAT volume made by mkfs.fat without a table gives no partition.

Usage: partition_check.py DC_DISC_IMAGE WORK_FOLDER
"""

import json
import pathlib
import shutil
import subprocess
import sys

MIB = 1024 * 1024

LAYOUTS = {
    "mbr": (
        64,
        "label: dos\n"
        "start=2048, size=20480, type=c, bootable\n"
        "start=22528, size=10240, type=7\n"
        "start=34816, size=90000, type=5\n"
        "start=36864, size=20000, type=83\n"
        "start=59392, size=20000, type=6\n",
    ),
    "gpt": (
        64,
        "label: gpt\n"
        'start=2048, size=4096, type=C12A7328-F81F-11D2-BA4B-00A0C93EC93B, name="EFI system partition"\n'
        'start=6144, size=20000, type=EBD0A0A2-B9E5-4433-87C0-68B6B72699C7, name="Daten"\n'
        'start=26624, size=8000, type=0FC63DAF-8483-4772-8E79-3D69D8477DE4, name="Linux root"\n',
    ),
}


def make_disk(path: pathlib.Path, mib: int, script: str) -> None:
    """Makes an empty image file and writes the partition table with sfdisk."""
    with open(path, "wb") as f:
        f.truncate(mib * MIB)
    subprocess.run(["sfdisk", "--quiet", "--no-reread", "--no-tell-kernel", str(path)],
                   input=script.encode(), check=True)


def sfdisk_lines(path: pathlib.Path) -> tuple[str, list[str]]:
    """Gives the scheme and the partitions as sfdisk reads them, in the line form of dc_disc_image."""
    out = subprocess.run(["sfdisk", "--json", str(path)], capture_output=True, check=True).stdout
    table = json.loads(out)["partitiontable"]
    scheme = {"dos": "MBR", "gpt": "GPT"}[table["label"]]
    lines = []
    for p in table.get("partitions", []):
        number = int(p["node"][len(str(path)):])
        if scheme == "MBR":
            kind = int(p["type"], 16)
            if kind in (0x05, 0x0F, 0x85):
                continue
            kind_text = f"{kind:02x}"
        else:
            kind_text = p["type"].upper()
        lines.append(f"{number}\t{p['start']}\t{p['size']}\t{kind_text}\t{p.get('name', '')}")
    return scheme, lines


def ours(tool: str, path: pathlib.Path) -> tuple[str, list[str]]:
    """Gives the scheme line and the partition lines of dc_disc_image."""
    out = subprocess.run([tool, "partitions", str(path)], capture_output=True, check=True, text=True).stdout
    lines = out.splitlines()
    return lines[0], lines[1:]


def compare(name: str, expected: tuple[str, list[str]], got: tuple[str, list[str]]) -> int:
    """Prints the result of one image and gives the number of failures."""
    if expected == got:
        print(f"{name}: OK ({len(got[1])} partitions)")
        return 0
    print(f"{name}: DIFFERENT\n  sfdisk:   {expected}\n  dc_fs:    {got}")
    return 1


def main() -> int:
    """Makes each image, reads it with both programs and compares the results."""
    if len(sys.argv) != 3:
        print(__doc__)
        return 2
    tool = sys.argv[1]
    work = pathlib.Path(sys.argv[2])
    work.mkdir(parents=True, exist_ok=True)
    failures = 0
    for name, (mib, script) in LAYOUTS.items():
        disk = work / f"{name}.img"
        make_disk(disk, mib, script)
        expected = sfdisk_lines(disk)
        failures += compare(name, expected, ours(tool, disk))
        if name == "gpt":
            damaged = work / "gpt-damaged.img"
            shutil.copyfile(disk, damaged)
            with open(damaged, "r+b") as f:
                f.seek(512 + 24)  # The "my LBA" field of the primary header: its CRC no longer agrees.
                f.write(b"\xff" * 8)
            failures += compare("gpt-damaged", ("GPT backup", expected[1]), ours(tool, damaged))
    volume = work / "fat.img"
    with open(volume, "wb") as f:
        f.truncate(32 * MIB)
    subprocess.run(["mkfs.fat", "-F", "32", str(volume)], capture_output=True, check=True)
    failures += compare("fat volume", ("None", []), ours(tool, volume))
    print("All partition tables agree" if failures == 0 else f"{failures} images differ")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
