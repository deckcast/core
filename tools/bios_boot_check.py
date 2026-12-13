#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Boots FAT32 images with the DeckCast BIOS boot code in QEMU (SeaBIOS).

Without --bootmgr, the script uses a test file in place of BOOTMGR
(libs/fs/tests/bios_boot/fake_bootmgr.asm). The file is about 400 KB, so it
uses many clusters, and the root folder has many entries before it. The test
file checks the drive number, the BPB at 0000:7C00 and the sum of its own
bytes, then stops QEMU with a result. Each image boots as an IDE disk and as
a USB drive.

With --bootmgr FILE, the script puts a real Windows BOOTMGR (for example
C:\\Windows\\Boot\\PCAT\\bootmgr) on the volume, without a BCD store. BOOTMGR
then shows its error screen about \\Boot\\BCD. The script reads the text
screen through the QEMU monitor (TCP) and passes when that screen shows.
CI runs this mode on Windows, where BOOTMGR is part of the system.

It needs qemu-system-x86_64 on the PATH, and nasm without --bootmgr.

Usage: bios_boot_check.py DC_FAT_IMAGE [--bootmgr FILE]
"""

import pathlib
import socket
import struct
import subprocess
import sys
import tempfile
import time

ROOT = pathlib.Path(__file__).resolve().parent.parent
FAKE = ROOT / "libs" / "fs" / "tests" / "bios_boot" / "fake_bootmgr.asm"
FAKE_BYTES = 400 * 1024 + 6
HIDDEN = 2048


def fake_bootmgr(folder):
    """Makes the test BOOTMGR: the assembled code, a pattern, and a last word that makes the word sum 0."""
    code_path = folder / "fake.bin"
    subprocess.run(["nasm", "-f", "bin", "-o", str(code_path), str(FAKE)], check=True)
    data = bytearray(code_path.read_bytes())
    struct.pack_into("<II", data, 4, FAKE_BYTES // 2, HIDDEN)
    while len(data) < FAKE_BYTES - 2:
        data.append((len(data) * 7 + (len(data) >> 9)) & 0xFF)
    total = sum(struct.unpack_from(f"<{len(data) // 2}H", data)) & 0xFFFF
    data += struct.pack("<H", (0x10000 - total) & 0xFFFF)
    path = folder / "BOOTMGR"
    path.write_bytes(bytes(data))
    return path


def filler_files(folder, count):
    """Makes small files with long names, so the root folder has many entries before BOOTMGR."""
    paths = []
    for i in range(count):
        path = folder / f"A long file name number {i:03}.txt"
        path.write_text(f"file {i}\n")
        paths.append(path)
    return paths


def qemu_command(image, usb):
    """Gives the QEMU command line that boots the image as an IDE disk or as a USB drive."""
    command = ["qemu-system-x86_64", "-m", "64", "-display", "none", "-no-reboot",
               "-device", "isa-debug-exit,iobase=0xf4,iosize=0x04"]
    if usb:
        command += ["-device", "qemu-xhci", "-drive", f"if=none,id=stick,format=raw,file={image}",
                    "-device", "usb-storage,drive=stick,bootindex=0"]
    else:
        command += ["-drive", f"if=ide,format=raw,file={image}"]
    return command


def boot_fake(image, usb):
    """Boots an image with the test BOOTMGR. Gives True when the test file reports that all is correct."""
    command = qemu_command(image, usb) + ["-serial", "stdio"]
    try:
        run = subprocess.run(command, capture_output=True, text=True, timeout=120)
    except subprocess.TimeoutExpired:
        print("  QEMU did not stop in 120 s")
        return False
    print("  " + run.stdout.strip().replace("\n", "\n  "))
    return run.returncode == (0x10 << 1 | 1) and "RESULT=OK" in run.stdout


def screen_text(monitor, folder):
    """Reads the 80 x 25 text screen of the VM with the QEMU monitor."""
    dump = folder / "screen.bin"
    dump.unlink(missing_ok=True)
    monitor.sendall(f'pmemsave 0xb8000 4000 "{dump.as_posix()}"\n'.encode())
    for _ in range(50):
        if dump.exists() and dump.stat().st_size == 4000:
            break
        time.sleep(0.1)
    if not dump.exists():
        return ""
    cells = dump.read_bytes()
    return "\n".join(bytes(cells[row * 160:(row + 1) * 160:2]).decode("latin-1") for row in range(25))


def free_port():
    """Gives a free TCP port of the local host for the QEMU monitor."""
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as probe:
        probe.bind(("127.0.0.1", 0))
        return probe.getsockname()[1]


def boot_real(image, usb, folder):
    """Boots an image with a real BOOTMGR and no BCD. Gives True when the BOOTMGR error screen shows."""
    port = free_port()
    command = qemu_command(image, usb) + ["-monitor", f"tcp:127.0.0.1:{port},server,nowait"]
    qemu = subprocess.Popen(command)
    try:
        monitor = None
        for _ in range(100):
            try:
                monitor = socket.create_connection(("127.0.0.1", port))
                break
            except OSError:
                time.sleep(0.1)
        if monitor is None:
            print("  Cannot connect to the QEMU monitor")
            return False
        text = ""
        for _ in range(90):
            time.sleep(1)
            text = screen_text(monitor, folder)
            if "Windows Boot Manager" in text or "\\Boot\\BCD" in text:
                print("  " + "\n  ".join(line.rstrip() for line in text.splitlines() if line.strip()))
                monitor.close()
                return True
        print("  The screen did not show BOOTMGR:\n  " +
              "\n  ".join(line.rstrip() for line in text.splitlines() if line.strip()))
        monitor.close()
        return False
    finally:
        qemu.kill()
        qemu.wait()


def main():
    """Makes the images and boots each one."""
    if len(sys.argv) < 2:
        print(__doc__)
        return 2
    tool = sys.argv[1]
    real = sys.argv[sys.argv.index("--bootmgr") + 1] if "--bootmgr" in sys.argv else None
    failures = 0
    with tempfile.TemporaryDirectory() as name:
        folder = pathlib.Path(name)
        files = filler_files(folder, 40)
        files.append(pathlib.Path(real) if real else fake_bootmgr(folder))
        # 64 MiB has 512-byte clusters (BOOTMGR uses about 800); 600 MiB has 4 KiB clusters.
        for mib in (64, 600):
            image = folder / f"boot{mib}.img"
            subprocess.run([tool, str(image), str(mib), "--bios"] + [str(f) for f in files], check=True)
            for usb in (False, True):
                label = f"{mib} MiB image as {'a USB drive' if usb else 'an IDE disk'}"
                print(f"Boot the {label}:")
                ok = boot_real(image, usb, folder) if real else boot_fake(image, usb)
                print("  PASS" if ok else "  FAIL")
                failures += 0 if ok else 1
            image.unlink()
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
