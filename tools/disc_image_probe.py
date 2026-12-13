#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Writes variants of the CloneCD files of disc_image_check.py and
shows the track list that libmirage gives for each variant. It is a temporary
diagnostic: it never fails.

Usage: disc_image_probe.py MIRAGE_CHECK WORK_FOLDER
"""

import pathlib
import shutil
import subprocess
import sys

RAW = 2352


def mirage(program: str, image: pathlib.Path) -> str:
    """Gives the track lines of libmirage for an image."""
    result = subprocess.run([program, str(image)], capture_output=True, text=True, check=False)
    return (result.stdout + result.stderr).strip()


def ccd_compact(work: pathlib.Path, name: str, gap_first: int, gap_end: int, shift_index: bool) -> pathlib.Path:
    """Removes the sectors between the sessions from the IMG file, and moves the TRACK indexes when asked."""
    img = (work / f"{name}.img").read_bytes()
    out = work / f"probe-{name}-compact{gap_end}{'-shift' if shift_index else ''}"
    out.with_suffix(".img").write_bytes(img[:gap_first * RAW] + img[gap_end * RAW:])
    sub = work / f"{name}.sub"
    if sub.exists():
        s = sub.read_bytes()
        out.with_suffix(".sub").write_bytes(s[:gap_first * 96] + s[gap_end * 96:])
    text = (work / f"{name}.ccd").read_text()
    if shift_index:
        lines = []
        in_track2 = False
        for line in text.splitlines():
            if line.startswith("[TRACK"):
                in_track2 = line.strip() == "[TRACK 2]"
            if in_track2 and line.startswith("INDEX"):
                key, value = line.split("=")
                line = f"{key}={int(value) - (gap_end - gap_first)}"
            lines.append(line)
        text = "\n".join(lines) + "\n"
    out.with_suffix(".ccd").write_text(text)
    return out.with_suffix(".ccd")


def main() -> int:
    """Writes the variants and shows the libmirage tracks."""
    if len(sys.argv) != 3:
        print(__doc__, file=sys.stderr)
        return 0
    program, work = sys.argv[1], pathlib.Path(sys.argv[2])
    probes = []
    if (work / "out-sessions.ccd").exists():
        # Session 1 ends at 400; the program area of session 2 starts at 11650 (index 0 of track 2).
        probes.append(ccd_compact(work, "out-sessions", 400, 11650, False))
        probes.append(ccd_compact(work, "out-sessions", 400, 11650, True))
        probes.append(ccd_compact(work, "out-sessions", 400, 11800, False))
    for probe in probes:
        print(f"probe {probe.name}:\n{mirage(program, probe)}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
