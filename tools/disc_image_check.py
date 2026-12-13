#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Checks the disc images that dc_disc_image writes with libmirage (CDemu).

The script makes source images: an ISO file, a CUE sheet of a mixed-mode
disc (a Mode 1 track, an audio track with a stored pregap and an audio track
with a pregap that the file does not hold) and a CUE sheet with two sessions.
dc_disc_image writes each source as an Alcohol image (MDS, MDF), a Nero
image (NRG), a DiscJuggler image (CDI) and a CloneCD image, and the CloneCD image of the mixed-mode
disc again as Alcohol and Nero images with the sub-channel. For each file, three track lists must be
the same: "dc_disc_image tracks" of the source, "dc_disc_image tracks" of the
file, and the output of mirage_check, which reads the file with libmirage.
libmirage is a black box here: only its results are used.

Usage: disc_image_check.py DC_DISC_IMAGE MIRAGE_CHECK ISO WORK_FOLDER
"""

import pathlib
import random
import subprocess
import sys

RAW = 2352


def tracks(program: str, image: pathlib.Path) -> str:
    """Gives the track lines that a program writes for an image."""
    result = subprocess.run([program, "tracks", str(image)] if "dc_disc_image" in pathlib.Path(program).name
                            else [program, str(image)], capture_output=True, text=True, check=False)
    if result.returncode != 0:
        raise RuntimeError(f"{program} failed on {image} (exit code {result.returncode}): {result.stderr.strip()}")
    return result.stdout


def convert(tool: str, source: pathlib.Path, output: pathlib.Path) -> None:
    """Writes a source image as another container."""
    subprocess.run([tool, "convert", str(source), str(output)], check=True)


def msf(lba: int) -> str:
    """Gives a CUE sheet time (MM:SS:FF) of a sector count."""
    return f"{lba // 4500:02d}:{lba // 75 % 60:02d}:{lba % 75:02d}"


def audio(count: int, rng: random.Random) -> bytes:
    """Gives random audio sectors."""
    return rng.randbytes(count * RAW)


def make_sources(tool: str, iso: pathlib.Path, work: pathlib.Path) -> list[pathlib.Path]:
    """Writes the CUE sheets and their BIN files, and gives the sources."""
    rng = random.Random(1)
    convert(tool, iso, work / "data.ccd")
    data = (work / "data.img").read_bytes()
    data_sectors = len(data) // RAW
    (work / "mixed.bin").write_bytes(data + audio(150 + 400, rng) + audio(200, rng))
    (work / "mixed.cue").write_text(
        'FILE "mixed.bin" BINARY\n'
        "  TRACK 01 MODE1/2352\n    INDEX 01 00:00:00\n"
        f"  TRACK 02 AUDIO\n    INDEX 00 {msf(data_sectors)}\n    INDEX 01 {msf(data_sectors + 150)}\n"
        f"  TRACK 03 AUDIO\n    PREGAP 00:02:00\n    INDEX 01 {msf(data_sectors + 550)}\n")
    (work / "audio.bin").write_bytes(audio(400, rng))
    (work / "second.bin").write_bytes(data[:100 * RAW])
    (work / "sessions.cue").write_text(
        'REM SESSION 01\nFILE "audio.bin" BINARY\n  TRACK 01 AUDIO\n    INDEX 01 00:00:00\n'
        'REM SESSION 02\nFILE "second.bin" BINARY\n  TRACK 02 MODE1/2352\n    INDEX 01 00:00:00\n')
    return [iso, work / "mixed.cue", work / "sessions.cue"]


def main() -> int:
    """Writes the images and compares the track lists."""
    if len(sys.argv) != 5:
        print(__doc__, file=sys.stderr)
        return 2
    tool, mirage, iso, work = sys.argv[1], sys.argv[2], pathlib.Path(sys.argv[3]), pathlib.Path(sys.argv[4])
    work.mkdir(parents=True, exist_ok=True)
    checks: list[tuple[pathlib.Path, pathlib.Path]] = []
    for source in make_sources(tool, iso, work):
        for kind in ("mds", "nrg", "cdi", "ccd"):
            output = work / f"out-{source.stem}.{kind}"
            convert(tool, source, output)
            checks.append((source, output))
    for kind in ("mds", "nrg"):
        convert(tool, work / "out-mixed.ccd", work / f"out-mixed-sub.{kind}")
        checks.append((work / "mixed.cue", work / f"out-mixed-sub.{kind}"))

    failures = 0
    for source, output in checks:
        expected = tracks(tool, source)
        ours = tracks(tool, output)
        try:
            theirs = tracks(mirage, output)
        except RuntimeError as error:
            theirs = str(error)
        good = expected == ours == theirs
        failures += 0 if good else 1
        print(f"{'ok  ' if good else 'FAIL'} {output.name} (from {source.name})")
        if not good:
            print(f"  source:         {expected.strip()}\n  dc_disc_image:  {ours.strip()}\n  libmirage:      {theirs.strip()}")
    print(f"{len(checks) - failures} of {len(checks)} images are the same in libmirage")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
