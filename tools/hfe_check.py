#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Checks the HFE reader against Greaseweazle, which is a black box here.

For each floppy format of the list, the script writes a flat image of random
bytes. "gw convert" of Greaseweazle encodes it as an HFEv1 file and as an
HFEv3 file. "dc_disc_image hfe" decodes each HFE file into a flat image, and
that image must be the same as the source: the same size and the same bytes,
with no missing or bad sectors.

Usage: hfe_check.py DC_DISC_IMAGE GW WORK_FOLDER
"""

import pathlib
import random
import subprocess
import sys

FORMATS = [
    # (Greaseweazle format, image bytes, sectors on a track side, sector bytes)
    ("ibm.720", 737280, 9, 512),
    ("ibm.1440", 1474560, 18, 512),
    ("akai.800", 819200, 5, 1024),
    ("akai.1600", 1638400, 10, 1024),
    ("ensoniq.800", 819200, 10, 512),
    ("ensoniq.1600", 1638400, 20, 512),
]


def check(tool: str, gw: str, work: pathlib.Path, name: str, size: int, spt: int, sector: int, version: int) -> bool:
    """Converts one random image to HFE with gw and decodes it with dc_disc_image. Gives True when they agree."""
    rng = random.Random(f"{name}-{version}")
    source = work / f"{name}.img"
    source.write_bytes(rng.randbytes(size))
    hfe = work / f"{name}-v{version}.hfe"
    flat = work / f"{name}-v{version}.out"
    for path in (hfe, flat):
        path.unlink(missing_ok=True)
    subprocess.run([gw, "convert", "--format", name, str(source), f"{hfe}::version={version}"], check=True,
                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    result = subprocess.run([tool, "hfe", str(hfe), str(flat)], capture_output=True, text=True, check=False)
    if result.returncode != 0:
        print(f"FAIL: {name} v{version}: {result.stderr.strip()}")
        return False
    fields = result.stdout.split("\t")
    want = [f"HFEv{version}", "80", "2", str(spt), str(sector), "0", "0", str(size)]
    if fields[:8] != want:
        print(f"FAIL: {name} v{version}: got {fields[:8]}, expected {want}")
        return False
    if flat.read_bytes() != source.read_bytes():
        print(f"FAIL: {name} v{version}: the decoded image is not the same as the source")
        return False
    print(f"OK: {name} v{version}")
    return True


def main() -> int:
    """Runs the checks."""
    if len(sys.argv) != 4:
        print(__doc__)
        return 2
    tool, gw, work = sys.argv[1], sys.argv[2], pathlib.Path(sys.argv[3])
    work.mkdir(parents=True, exist_ok=True)
    ok = True
    for name, size, spt, sector in FORMATS:
        for version in (1, 3):
            ok = check(tool, gw, work, name, size, spt, sector, version) and ok
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
