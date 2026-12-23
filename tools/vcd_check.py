#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Checks the Video CD and Super Video CD images of dc_vcd with GNU VCDImager.

The ffmpeg program (a black box) encodes two short tracks and a still with its
VCD and SVCD targets, for NTSC and for PAL. dc_vcd_sample makes a disc from
them: track 1 with entries near 2 and 4 s, track 2, and a menu that plays each
track with a number.

vcd-info must find the format, the tracks, the entries and the playback
control, and must print no warning about the image. vcdxrip must give back the
two tracks. On a Video CD, the bytes must be the bytes of the source files.

Usage: vcd_check.py DC_VCD_SAMPLE WORK_FOLDER
"""

import pathlib
import re
import shutil
import subprocess
import sys


def run(args, **kwargs):
    """Runs a program, stops the check when it fails, and gives its output."""
    result = subprocess.run([str(a) for a in args], capture_output=True, text=True, errors="replace", **kwargs)
    if result.returncode != 0:
        sys.exit(f"{args[0]} failed ({result.returncode}):\n{result.stdout}\n{result.stderr}")
    return result.stdout + result.stderr


def check(condition, message):
    """Stops the check with a message when the condition is false."""
    if not condition:
        sys.exit("FAIL: " + message)


def encode(path, seconds, source, target):
    """Encodes a test picture and a tone into a program stream with ffmpeg."""
    run(["ffmpeg", "-nostdin", "-loglevel", "error", "-y", "-f", "lavfi", "-i", source,
         "-f", "lavfi", "-i", "sine=frequency=440:sample_rate=44100", "-t", seconds, "-target", target,
         "-ac", "2", path])


def check_disc(sample, work, system, kind):
    """Makes one disc and reads it with vcd-info and vcdxrip."""
    folder = work / f"{system}-{kind}"
    folder.mkdir(parents=True)
    tracks = [folder / "one.mpg", folder / "two.mpg"]
    encode(tracks[0], "6", "testsrc", f"{system}-{kind}")
    encode(tracks[1], "3", "testsrc2", f"{system}-{kind}")
    encode(folder / "menu.mpg", "1", "smptebars", f"{system}-{kind}")
    run([sample, kind, folder / "disc", f"{tracks[0]}@2,4", tracks[1], "--menu", folder / "menu.mpg"])

    report = run(["vcd-info", "-c", folder / "disc.cue", "-f", "-E", "-I", "-L", "-p", "-T"])
    video_cd = kind == "vcd"
    check(("VCD 2.0 detected" if video_cd else "SVCD detected") in report, "the format is not found")
    check(not re.search(r"WARN|ERROR", report), "vcd-info has a warning:\n" + report)
    entries = re.findall(r"ENTRY\[\d+\]: track# +(\d)", report)
    check(entries == ["1", "1", "1", "2"], f"the entries are {entries}")
    check(len(re.findall(r"^ +\d: \d\d:\d\d:\d\d +\d+ +XA", report, re.M)) == 3, "the disc does not have 3 tracks")
    check("play-item: SEGMENT[0]" in report, "the menu does not show the segment item")
    check("play-item[0]: SEQUENCE[1]" in report, "number 2 does not play track 2")
    check(re.search(rf"SEGMENT\[0+\].*\n.*video: {system.upper()} (motion|stream)", report),
          "the TV system of the menu is not correct")

    out = folder / "rip"
    out.mkdir()
    run(["vcdxrip", "-c", folder / "disc.cue"], cwd=out)
    for number, track in enumerate(tracks, 1):
        got = (out / f"avseq{number:02d}.mpg").read_bytes()
        want = track.read_bytes()
        check(len(got) == len(want), f"track {number} has {len(got)} bytes, not {len(want)}")
        # The disc writer fills the scan information of a Super Video CD.
        check(not video_cd or got == want, f"track {number} has other bytes")
    print(f"{system} {kind}: ok")


def main():
    """Checks the four kinds of disc."""
    sample = pathlib.Path(sys.argv[1]).resolve()
    work = pathlib.Path(sys.argv[2]).resolve()
    shutil.rmtree(work, ignore_errors=True)
    for system in ("ntsc", "pal"):
        for kind in ("vcd", "svcd"):
            check_disc(sample, work, system, kind)


if __name__ == "__main__":
    main()
