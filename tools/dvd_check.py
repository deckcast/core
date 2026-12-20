#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Checks the DVD-Video authoring of dc_dvd with lsdvd and libdvdnav.

The ffmpeg program (a black box) encodes a menu of 1 s and two titles of 20 s
and 6 s with its DVD target, for NTSC and for PAL. dc_dvd_sample authors a
VIDEO_TS folder from them: a menu with four buttons (title 1, chapter 2 of
title 1, a playlist of both titles and a script), title 1 with chapters at 0,
7 and 14 s, and title 2. The menu has a start script and the playlist ends in
a script without a jump.

lsdvd (libdvdread) must read the IFO files: three titles (title 1, title 2
and the playlist), the frame size and rate of the standard, one AC-3 stream
and three chapters in title 1 with lengths near 7, 7 and 6 s.

tools/dvd_nav_check.c plays the folder with libdvdnav (as a DVD player) once
for each button. The menu must show four buttons at their places. Button 1
must play chapters 1 to 3 of title 1, button 2 chapters 2 and 3, and button 3
title 3 (the playlist) with the cells of both titles. Button 4 runs a script
that uses registers, a system register and compares, and must play chapter 3
of title 1 only. Each one must then come back to the menu.

Usage: dvd_check.py DC_DVD_SAMPLE WORK_FOLDER
"""

import ast
import os
import pathlib
import shutil
import subprocess
import sys


def run(args, **kwargs):
    """Runs a program, stops the check when it fails, and gives its output."""
    result = subprocess.run(args, capture_output=True, text=True, **kwargs)
    if result.returncode != 0:
        sys.exit(f"{args[0]} failed ({result.returncode}):\n{result.stdout}\n{result.stderr}")
    return result.stdout


def encode(path, seconds, source, rate, size, target):
    """Encodes a test picture and a tone into a DVD program stream with ffmpeg."""
    joint = ":" if "=" in source else "="
    run(["ffmpeg", "-nostdin", "-loglevel", "error", "-y",
         "-f", "lavfi", "-i", f"{source}{joint}size={size}:rate={rate}",
         "-f", "lavfi", "-i", "sine=frequency=440:sample_rate=48000",
         "-t", str(seconds), "-target", target, "-aspect", "4:3", str(path)])


def lsdvd(folder):
    """Reads the folder with lsdvd and gives its report as a dictionary."""
    out = run(["lsdvd", "-x", "-Oy", str(folder)])
    text = out[out.index("{"):]
    return ast.literal_eval(text)


def check(condition, message):
    """Stops the check with a message when the condition is false."""
    if not condition:
        sys.exit("FAIL: " + message)


def check_lsdvd(folder, ntsc):
    """Checks the titles, the video, the audio and the chapters that lsdvd reads."""
    report = lsdvd(folder)
    tracks = report["track"]
    check(len(tracks) == 3, f"lsdvd gives {len(tracks)} titles, not 3")
    for track in tracks:
        check(track["width"] == 720, f"title {track['ix']} width {track['width']}")
        check(track["height"] == (480 if ntsc else 576), f"title {track['ix']} height {track['height']}")
        check(track["format"] == ("NTSC" if ntsc else "PAL"), f"title {track['ix']} format {track['format']}")
        check(len(track["audio"]) == 1 and track["audio"][0]["format"] == "ac3", f"title {track['ix']} audio")
    one = tracks[0]
    check(len(one["chapter"]) == 3, f"title 1 has {len(one['chapter'])} chapters, not 3")
    lengths = [c["length"] for c in one["chapter"]]
    for got, want in zip(lengths, [7.0, 7.0, 6.0]):
        check(abs(got - want) < 0.8, f"title 1 chapter lengths {lengths}")
    check(abs(one["length"] - 20.0) < 0.2, f"title 1 length {one['length']}")
    check(abs(tracks[1]["length"] - 6.0) < 0.2, f"title 2 length {tracks[1]['length']}")
    check(abs(tracks[2]["length"] - 26.0) < 0.4, f"playlist length {tracks[2]['length']}")
    print(f"  lsdvd: 3 titles, chapters {lengths}")


def play(nav_check, folder, button):
    """Plays the folder with libdvdnav, activates a menu button and gives the event lines."""
    out = run([str(nav_check), str(folder), str(button)])
    known = {"titles", "button", "menu-cell", "title-cell", "back-in-menu", "stop", "error"}
    # libdvdread also prints its own messages on the standard output.
    return [line.split() for line in out.splitlines() if line.split() and line.split()[0] in known]


def check_navigation(nav_check, folder, ntsc):
    """Checks the menu buttons and the playback of each button with libdvdnav."""
    height = 480 if ntsc else 576
    expected_cells = {1: [(1, 1), (1, 2), (1, 3)], 2: [(1, 2), (1, 3)], 4: [(1, 3)]}
    for button in (1, 2, 3, 4):
        lines = play(nav_check, folder, button)
        check(lines[0][:3] == ["titles", "3", "3"], f"libdvdnav gives {lines[0]}")
        buttons = [[int(v) for v in line[1:]] for line in lines if line[0] == "button"]
        check(len(buttons) == 4, f"the menu has {len(buttons)} buttons, not 4")
        check(buttons[0][1] == round(0.15 * 720) and buttons[0][2] == round(0.40 * height),
              f"button 1 is at {buttons[0][1:5]}")
        check(buttons[0][8] == 2 and buttons[1][7] == 1, f"button neighbours {buttons}")
        cells = [(int(line[1]), int(line[2])) for line in lines if line[0] == "title-cell"]
        check(lines[-1] == ["back-in-menu"], f"button {button} ends with {lines[-1]}")
        if button in expected_cells:
            check(cells == expected_cells[button], f"button {button} plays {cells}")
        else:
            check(len(cells) == 4 and all(t == 3 for t, _ in cells), f"button 3 plays {cells}")
        print(f"  libdvdnav: button {button} plays {cells}, then the menu")


def main():
    """Encodes the streams, authors the folders and checks them."""
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    sample = pathlib.Path(sys.argv[1]).resolve()
    work = pathlib.Path(sys.argv[2]).resolve()
    shutil.rmtree(work, ignore_errors=True)
    work.mkdir(parents=True)
    here = pathlib.Path(__file__).resolve().parent
    nav_check = work / "dvd_nav_check"
    cflags = run(["pkg-config", "--cflags", "--libs", "dvdnav"]).split()
    run(["cc", "-O1", "-o", str(nav_check), str(here / "dvd_nav_check.c")] + cflags)
    for standard, rate, target in (("ntsc", "30000/1001", "ntsc-dvd"), ("pal", "25", "pal-dvd")):
        print(f"{standard}:")
        ntsc = standard == "ntsc"
        size = "720x480" if ntsc else "720x576"
        streams = work / standard
        streams.mkdir()
        encode(streams / "menu.mpg", 1, "color=c=navy", rate, size, target)
        encode(streams / "one.mpg", 20, "testsrc", rate, size, target)
        encode(streams / "two.mpg", 6, "smptebars", rate, size, target)
        folder = streams / "disc"
        run([str(sample), standard, str(streams / "menu.mpg"), str(streams / "one.mpg"), str(streams / "two.mpg"),
             str(folder)])
        check((folder / "VIDEO_TS" / "VIDEO_TS.IFO").is_file(), "no VIDEO_TS.IFO")
        check((folder / "AUDIO_TS").is_dir(), "no AUDIO_TS")
        check_lsdvd(folder, ntsc)
        check_navigation(nav_check, folder, ntsc)
    print("OK")


if __name__ == "__main__":
    os.environ.setdefault("LC_ALL", "C")
    main()
