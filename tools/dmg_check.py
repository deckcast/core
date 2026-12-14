#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Checks the DMG reader and writer against hdiutil, which is a black box here.

The script runs on macOS. hdiutil makes a small HFS+ disk image and a raw copy
of its sectors (UDTO). Then:

1. hdiutil converts the image to each kind: UDRO, UDCO (ADC), UDZO, UDBZ, ULFO,
   ULMO, a sparse image, a sparse image with small bands, a sparse bundle,
   encrypted images (AES-128 and AES-256: UDZO, UDRO, sparse image, sparse
   bundle) and a segmented image. "dc_dmg raw" must give the same sectors as
   the raw copy.
2. "dc_dmg write" writes the raw copy as raw, zlib, bzip2, LZFSE and LZMA
   images, and as encrypted images (AES-128 and AES-256). hdiutil converts each
   back to raw sectors, which must be the same as the raw copy.

Usage: dmg_check.py DC_DMG WORK_FOLDER
"""

import os
import pathlib
import subprocess
import sys

PASSWORD = "deckcast"


def run(args: list, password: bool = False, timeout: int = 300) -> subprocess.CompletedProcess:
    """Runs a command. With password, the password goes to its standard input. Stops it after timeout seconds; a
    command that waits gives exit code 124."""
    try:
        return subprocess.run([str(a) for a in args], input=PASSWORD if password else "", text=True,
                              capture_output=True, timeout=timeout, check=False)
    except subprocess.TimeoutExpired as e:
        def text(b) -> str:
            """Gives the output that the command wrote before it was stopped."""
            return b.decode(errors="replace") if isinstance(b, bytes) else (b or "")
        return subprocess.CompletedProcess(args, 124, text(e.stdout),
                                           "the command waited too long; " + text(e.stderr)[-4000:])


def show_head(image: pathlib.Path) -> None:
    """Prints the first 768 bytes of an encrypted file (the token file of a bundle) in hexadecimal, to find the
    fields that hdiutil writes."""
    path = image / "token" if image.is_dir() else image
    data = path.read_bytes()[:768]
    for at in range(0, len(data), 32):
        print(f"    {at:04x}: {data[at:at + 32].hex()}")


def read_encrypted(image: pathlib.Path, out: pathlib.Path) -> subprocess.CompletedProcess:
    """Gives the sectors of an encrypted image as hdiutil sees them: "hdiutil convert -stdinpass" takes the password
    for the new image, so the image is attached with the password and its whole-disk device is copied."""
    r = run(["hdiutil", "attach", "-stdinpass", "-nomount", "-readonly", "-noverify", "-noautofsck", image], True, 120)
    devices = [ln.split()[0] for ln in r.stdout.splitlines() if ln.startswith("/dev/disk")]
    if r.returncode != 0 or not devices:
        return r
    disk = min(devices, key=len)
    copy = run(["dd", f"if={disk.replace('/dev/disk', '/dev/rdisk')}", f"of={out}", "bs=1m"], False, 120)
    run(["hdiutil", "detach", disk], False, 60)
    return copy


def show_difference(raw: bytes, got: bytes) -> None:
    """Prints where the sectors of got differ from the raw copy, and where the known text is in each."""
    bad = [i for i in range(0, len(raw), 512) if raw[i:i + 512] != got[i:i + 512]]
    zero = sum(1 for i in bad if got[i:i + 512].count(0) == 512)
    runs = []
    for i in bad:
        if runs and runs[-1][1] == i:
            runs[-1][1] = i + 512
        else:
            runs.append([i, i + 512])
    print(f"    {len(bad)} sectors differ ({zero} of them are zero in dc_dmg), ranges: "
          + " ".join(f"{a:#x}-{b:#x}" for a, b in runs[:12]))
    mark = b"DeckCast sample text"
    print(f"    text in raw at {raw.find(mark):#x}, in dc_dmg at {got.find(mark):#x}")
    if bad:
        print(f"    first bad sector raw: {raw[bad[0]:bad[0] + 32].hex()}")
        print(f"    first bad sector got: {got[bad[0]:bad[0] + 32].hex()}")


def find_iv(raw: bytes, got: bytes, log: str) -> None:
    """TEMP: for a sector where only the first 16 bytes are wrong, finds the block number of the IV that hdiutil
    used. The log has the HMAC key that dc_dmg prints when DC_DMG_DEBUG_KEYS is set."""
    import hashlib
    import hmac
    key = next((ln.split("=", 1)[1].strip() for ln in log.splitlines() if ln.startswith("hmac=")), "")
    if not key:
        print("    no HMAC key in the log")
        return
    k = bytes.fromhex(key)
    table = {int.from_bytes(hmac.new(k, n.to_bytes(4, "big"), hashlib.sha1).digest()[:16], "big"): n
             for n in range(1 << 21)}
    shown = 0
    for i in range(0, len(raw), 512):
        a, b = raw[i:i + 512], got[i:i + 512]
        if a == b or a[16:] != b[16:] or shown >= 12:
            continue
        shown += 1
        diff = int.from_bytes(a[:16], "big") ^ int.from_bytes(b[:16], "big")
        hits = [(n, table[iv ^ diff]) for iv, n in table.items() if iv ^ diff in table]
        print(f"    sector {i:#x} (disk block {i // 512}): IV blocks (ours, hdiutil) {hits[:3]}")


def same_sectors(raw: bytes, got: bytes) -> bool:
    """Tells if got holds the raw sectors; got can have more zero sectors at the end (a sparse image rounds up)."""
    return got[:len(raw)] == raw and got[len(raw):].count(0) == len(got) - len(raw)


def main() -> int:
    """Makes the images, runs the checks and gives 1 when one fails."""
    tool, work = pathlib.Path(sys.argv[1]).resolve(), pathlib.Path(sys.argv[2])
    os.environ["DC_DMG_DEBUG_KEYS"] = "1"  # TEMP: find_iv() needs the HMAC key.
    work.mkdir(parents=True, exist_ok=True)
    os.chdir(work)
    src = work / "src"
    src.mkdir(exist_ok=True)
    (src / "random.bin").write_bytes(os.urandom(3_000_000))
    (src / "text.txt").write_bytes(b"DeckCast sample text\n" * 100_000)
    for name in ("base.dmg", "raw.cdr"):
        if (work / name).exists():
            (work / name).unlink()
    r = run(["hdiutil", "create", "-size", "12m", "-fs", "HFS+", "-volname", "DUB", "-srcfolder", src,
             "-format", "UDRW", "base.dmg"])
    if r.returncode != 0:
        print(r.stdout, r.stderr)
        return 1
    run(["hdiutil", "convert", "base.dmg", "-format", "UDTO", "-o", "raw"])
    raw = (work / "raw.cdr").read_bytes()
    failures = 0

    # 1. Images that hdiutil makes, read by dc_dmg.
    made = []
    for kind in ("UDRO", "UDCO", "UDZO", "UDBZ", "ULFO", "ULMO", "UDSP", "UDSB"):
        made.append((f"plain-{kind}", ["-format", kind], False))
    made.append(("smallband", ["-format", "UDSP", "-imagekey", "sparse-band-size=16"], False))
    for kind in ("UDZO", "UDRO", "UDSP", "UDSB"):
        for bits in ("128", "256"):
            made.append((f"enc{bits}-{kind}", ["-format", kind, "-encryption", f"AES-{bits}", "-stdinpass"], True))
    for name, args, password in made:
        r = run(["hdiutil", "convert", "base.dmg", *args, "-o", name], password)
        if r.returncode != 0:
            print(f"SKIP {name}: hdiutil cannot make it: {r.stderr.strip()}")
            continue
        image = next(p for p in work.iterdir()
                     if p.name.startswith(name + ".") and p.suffix in (".dmg", ".sparseimage", ".sparsebundle"))
        failures += check_read(tool, image, raw, password)
    r = run(["hdiutil", "segment", "-segmentSize", "3m", "-o", "seg", "plain-UDZO.dmg"])
    if r.returncode == 0:
        failures += check_read(tool, work / "seg.dmg", raw, False)
    r = run(["hdiutil", "segment", "-segmentSize", "3m", "-encryption", "AES-128", "-stdinpass", "-o", "segenc",
             "plain-UDZO.dmg"], True)
    if r.returncode == 0:
        failures += check_read(tool, work / "segenc.dmg", raw, True)

    # TEMP: the same read of an encrypted image that hdiutil made, to check the commands.
    control = work / "control-back.cdr"
    r = read_encrypted(work / "enc128-UDZO.dmg", control)
    print(f"control: exit {r.returncode}, same {control.exists() and same_sectors(raw, control.read_bytes())} "
          f"{r.stderr.strip()[-300:]}")

    # 2. Images that dc_dmg writes, read by hdiutil.
    written = [(f"ours-{c}", [c], False) for c in ("raw", "zlib", "bzip2", "lzfse", "lzma")]
    written += [(f"ours-aes{b}", ["zlib", PASSWORD, b], True) for b in ("128", "256")]
    for name, args, password in written:
        r = run([tool, "write", "raw.cdr", f"{name}.dmg", *args])
        if r.returncode != 0:
            print(f"FAIL {name}: dc_dmg cannot write it: {r.stderr.strip()}")
            failures += 1
            continue
        back = work / f"{name}-back.cdr"
        if back.exists():
            back.unlink()
        info = run(["hdiutil", "imageinfo", *(["-stdinpass"] if password else []), f"{name}.dmg"], password, 60)
        if password:
            show_head(work / f"{name}.dmg")
        if password:
            r = read_encrypted(work / f"{name}.dmg", back)
        else:
            r = run(["hdiutil", "convert", f"{name}.dmg", "-format", "UDTO", "-o", back.with_suffix("")], False, 120)
        if r.returncode != 0 or not back.exists() or not same_sectors(raw, back.read_bytes()):
            print(f"FAIL {name}: hdiutil does not give back the sectors: {r.stderr.strip()} {info.stderr.strip()}")
            failures += 1
        else:
            print(f"ok   {name} (hdiutil reads it)")
    print(f"{failures} failures")
    return 1 if failures else 0


def check_read(tool: pathlib.Path, image: pathlib.Path, raw: bytes, password: bool) -> int:
    """Reads an image with dc_dmg and compares its sectors with the raw copy. Gives 1 for a failure."""
    out = image.parent / (image.name + ".raw")
    r = run([tool, "raw", image, out, *([PASSWORD] if password else [])])
    if r.returncode != 0:
        print(f"FAIL {image.name}: {r.stderr.strip()}")
        if password:
            show_head(image)
        return 1
    if not same_sectors(raw, out.read_bytes()):
        print(f"FAIL {image.name}: other sectors ({out.stat().st_size} bytes, {len(raw)} expected)")
        show_difference(raw, out.read_bytes())
        if password:
            keys = run([tool, "raw", image, out, PASSWORD], False)
            find_iv(raw, out.read_bytes(), keys.stderr)
        return 1
    print(f"ok   {image.name}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
