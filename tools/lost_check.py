#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Checks the search for lost files against files that other programs write, which are black boxes here.

Pillow writes JPEG (baseline and progressive), PNG, GIF (with two frames) and
BMP files, the zipfile and wave modules of Python write ZIP, Word-like and
WAV files, and 7-Zip writes a 7z file when it is installed. Then:

- raw: the files are put at multiples of 512 bytes in a file of random bytes.
  "dc_disc_image lost" must find each file with its size and hash.
- FAT: mkfs.fat makes a FAT16 volume, mcopy (mtools) copies the files to it,
  and mdel deletes all of them. "dc_disc_image lost" searches the free
  clusters and must find each file with its size and hash.

Usage: lost_check.py DC_DISC_IMAGE WORK_FOLDER
"""

import io
import os
import pathlib
import random
import shutil
import subprocess
import sys
import wave
import zipfile

from PIL import Image


def fnv1a(data: bytes) -> str:
    """Gives the FNV-1a 64-bit hash of data as 16 hexadecimal digits."""
    h = 0xCBF29CE484222325
    for b in data:
        h = ((h ^ b) * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
    return f"{h:016x}"


def picture(rng: random.Random, size: tuple[int, int]) -> Image.Image:
    """Gives a picture with smooth colors and some noise, so that it compresses as a photo does."""
    w, h = size
    img = Image.new("RGB", size)
    img.putdata([((x * 255) // w, (y * 255) // h, rng.randrange(256)) for y in range(h) for x in range(w)])
    return img


def make_files(work: pathlib.Path) -> dict[str, bytes]:
    """Writes the test files and gives their names and data."""
    rng = random.Random(1999)
    files: dict[str, bytes] = {}

    def save(name: str, img: Image.Image, **kwargs) -> None:
        """Keeps the bytes of a picture that Pillow writes."""
        out = io.BytesIO()
        img.save(out, **kwargs)
        files[name] = out.getvalue()

    save("photo.jpg", picture(rng, (320, 240)), format="JPEG", quality=85)
    save("progressive.jpg", picture(rng, (200, 150)), format="JPEG", quality=80, progressive=True)
    save("picture.png", picture(rng, (160, 120)), format="PNG")
    frames = [picture(rng, (64, 48)).convert("P") for _ in range(2)]
    out = io.BytesIO()
    frames[0].save(out, format="GIF", save_all=True, append_images=frames[1:], duration=100, loop=0)
    files["animation.gif"] = out.getvalue()
    save("picture.bmp", picture(rng, (90, 70)), format="BMP")
    out = io.BytesIO()
    with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED) as z:
        z.writestr("notes.txt", "Lost and found\n" * 200)
        z.writestr("data.bin", rng.randbytes(20000))
    files["archive.zip"] = out.getvalue()
    out = io.BytesIO()
    with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED) as z:
        z.writestr("[Content_Types].xml", "<Types/>")
        z.writestr("word/document.xml", "<document>" + "text " * 500 + "</document>")
    files["letter.docx"] = out.getvalue()
    out = io.BytesIO()
    with wave.open(out, "wb") as w:
        w.setnchannels(2)
        w.setsampwidth(2)
        w.setframerate(44100)
        w.writeframes(rng.randbytes(44100))
    files["sound.wav"] = out.getvalue()
    if shutil.which("7z"):
        folder = work / "7z-input"
        folder.mkdir()
        (folder / "a.bin").write_bytes(rng.randbytes(30000))
        target = work / "packed.7z"
        subprocess.run(["7z", "a", "-bd", "-y", str(target), str(folder / "a.bin")], check=True, capture_output=True)
        files["packed.7z"] = target.read_bytes()
    return files


def compare(label: str, out: str, files: dict[str, bytes]) -> bool:
    """Compares the lines of "dc_disc_image lost" with the files: each file once, with its size and hash."""
    lines = out.splitlines()
    got = set()
    for line in lines[1:]:
        fields = line.split("\t")
        got.add((fields[0].rsplit(".", 1)[1], f"{fields[3]}\t{fields[4]}"))
    missing = [name for name, data in files.items()
               if (name.rsplit(".", 1)[1], f"{len(data)}\t{fnv1a(data)}") not in got]
    if missing:
        print(f"{label}: DIFFERENT (first line {lines[0] if lines else ''!r})")
        for name in missing:
            print(f"  missing: {name} ({len(files[name])} bytes)")
        for line in lines[1:]:
            print(f"  found:   {line}")
        return False
    print(f"{label}: OK ({len(files)} files found, {len(lines) - 1} items)")
    return True


def main() -> int:
    """Makes the files, the raw image and the FAT volume, and checks the search on both."""
    if len(sys.argv) != 3:
        print(__doc__)
        return 2
    tool = sys.argv[1]
    work = pathlib.Path(sys.argv[2]).resolve()
    if work.exists():
        shutil.rmtree(work)
    work.mkdir(parents=True)
    files = make_files(work)
    ok = True

    rng = random.Random(7)
    raw = bytearray(rng.randbytes(8192))
    for name in sorted(files):
        raw += bytes((-len(raw)) % 512)
        raw += files[name]
        raw += rng.randbytes(rng.randrange(1, 3000))
    raw += bytes((-len(raw)) % 512 + 8192)
    image = work / "raw.img"
    image.write_bytes(bytes(raw))
    out = subprocess.run([tool, "lost", str(image)], capture_output=True, check=False)
    if out.returncode != 0:
        print(f"raw: dc_disc_image failed: {out.stderr.decode(errors='replace')}")
        ok = False
    else:
        ok = compare("raw", out.stdout.decode("utf-8"), files) and ok

    env = dict(os.environ, MTOOLS_SKIP_CHECK="1", LC_ALL="C.UTF-8")
    image = work / "fat16.img"
    subprocess.run(["mkfs.fat", "-C", "-F", "16", str(image), "32768"], check=True, capture_output=True)
    src = work / "files"
    src.mkdir()
    for name, data in files.items():
        (src / name).write_bytes(data)
    subprocess.run(["mcopy", "-Q", "-i", str(image), *sorted(str(p) for p in src.iterdir()), "::/"], check=True,
                   env=env)
    for name in files:
        subprocess.run(["mdel", "-i", str(image), f"::/{name}"], check=True, env=env)
    out = subprocess.run([tool, "lost", str(image)], capture_output=True, check=False)
    if out.returncode != 0:
        print(f"FAT: dc_disc_image failed: {out.stderr.decode(errors='replace')}")
        ok = False
    else:
        text = out.stdout.decode("utf-8")
        if not text.startswith("FAT free space"):
            print(f"FAT: the first line is {text.splitlines()[0]!r}, not 'FAT free space'")
            ok = False
        ok = compare("FAT", text, files) and ok
    print("All lost-file searches agree" if ok else "Some lost-file searches differ")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
