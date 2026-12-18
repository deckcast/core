#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Prints the rows of the table of known MBR boot code in libs/fs/src/mbr_view.cpp.

The script only reads the boot code and writes SHA-256 values; it does not
write the bytes, because the boot code of other systems has other licenses.
Give it a folder with two subfolders:

  mssys/  the mbr_*.h headers of ms-sys (as in the Rufus source tree)
  x/      the unpacked Debian or Ubuntu packages syslinux-common, isolinux
          and grub-pc-bin, each in a folder with the package name

Paste the rows into kKnown. A Windows row also gets the SHA-256 of all 440
bytes of the English version, to tell an exact match from another language.

Usage: python3 -I mbr_boot_code_hashes.py FOLDER
"""
import hashlib, re, sys, pathlib

root = pathlib.Path(sys.argv[1])

def header(name):
    text = (root / "mssys" / name).read_text()
    body = text.split("{", 1)[1].split("}", 1)[0]
    return bytes(int(v, 16) for v in re.findall(r"0x([0-9a-fA-F]{2})", body))

def file(rel):
    return (root / "x" / rel).read_bytes()

def digest(code, length, masks):
    b = bytearray(code[:length].ljust(length, b"\0"))
    for a, e in masks:
        b[a:e] = bytes(e - a)
    return hashlib.sha256(bytes(b)).hexdigest()

grub_masks = [(0x03, 0x5A), (0x5C, 0x68)]
rows = [
    # name, family, data, length, masks, exact (english/full)
    ("Windows 7, 8, 10 and 11", "windows", header("mbr_win7.h"), 0x163, []),
    ("Windows Vista", "windows", header("mbr_vista.h"), 0x162, []),
    ("Windows 2000, XP and Server 2003", "windows", header("mbr_2000.h"), 0x12C, []),
    ("Windows 95 OSR2, 98 and ME", "windows", header("mbr_95b.h"), 440, [(0xDA, 0xE0)]),
    ("MS-DOS 3.3 to 6.22 and Windows 95", "dos", header("mbr_dos.h"), 440, []),
    ("MS-DOS (FDISK /MBR variant F2)", "dos", header("mbr_dos_f2.h"), 440, []),
    ("GRUB 2 (boot.img 2.12)", "grub", file("grub-pc-bin/usr/lib/grub/i386-pc/boot.img"), 440, grub_masks),
    ("GRUB 2 (Rufus variant)", "grub", header("mbr_grub2.h"), 432, grub_masks),
    ("GRUB 2 hybrid ISO (boot_hybrid.img 2.12)", "grub", file("grub-pc-bin/usr/lib/grub/i386-pc/boot_hybrid.img"), 432, grub_masks),
    ("Grub4DOS", "grub", header("mbr_grub.h"), 423, []),
    ("Syslinux 6 mbr.bin", "syslinux", file("syslinux-common/usr/lib/syslinux/mbr/mbr.bin"), 440, []),
    ("Syslinux 6 mbr_c.bin", "syslinux", file("syslinux-common/usr/lib/syslinux/mbr/extra/mbr_c.bin"), 440, []),
    ("Syslinux 6 mbr_f.bin", "syslinux", file("syslinux-common/usr/lib/syslinux/mbr/extra/mbr_f.bin"), 440, []),
    ("Syslinux 6 gptmbr.bin (hybrid GPT)", "syslinux", file("syslinux-common/usr/lib/syslinux/mbr/gptmbr.bin"), 440, []),
    ("Syslinux 6 gptmbr_c.bin", "syslinux", file("syslinux-common/usr/lib/syslinux/mbr/extra/gptmbr_c.bin"), 440, []),
    ("Syslinux 6 gptmbr_f.bin", "syslinux", file("syslinux-common/usr/lib/syslinux/mbr/extra/gptmbr_f.bin"), 440, []),
    ("Syslinux 6 altmbr.bin", "syslinux", file("syslinux-common/usr/lib/syslinux/mbr/altmbr.bin"), 439, []),
    ("Syslinux 6 altmbr_c.bin", "syslinux", file("syslinux-common/usr/lib/syslinux/mbr/extra/altmbr_c.bin"), 439, []),
    ("Syslinux 6 altmbr_f.bin", "syslinux", file("syslinux-common/usr/lib/syslinux/mbr/extra/altmbr_f.bin"), 439, []),
    ("ISOLINUX 6 hybrid ISO (isohdpfx.bin)", "syslinux", file("isolinux/usr/lib/ISOLINUX/isohdpfx.bin"), 432, []),
    ("ISOLINUX 6 hybrid ISO (isohdppx.bin)", "syslinux", file("isolinux/usr/lib/ISOLINUX/isohdppx.bin"), 432, []),
    ("ISOLINUX 6 hybrid ISO (isohdpfx_c.bin)", "syslinux", file("isolinux/usr/lib/ISOLINUX/extra/isohdpfx_c.bin"), 432, []),
    ("ISOLINUX 6 hybrid ISO (isohdpfx_f.bin)", "syslinux", file("isolinux/usr/lib/ISOLINUX/extra/isohdpfx_f.bin"), 432, []),
    ("ISOLINUX 6 hybrid ISO (isohdppx_c.bin)", "syslinux", file("isolinux/usr/lib/ISOLINUX/extra/isohdppx_c.bin"), 432, []),
    ("ISOLINUX 6 hybrid ISO (isohdppx_f.bin)", "syslinux", file("isolinux/usr/lib/ISOLINUX/extra/isohdppx_f.bin"), 432, []),
    ("Syslinux 6.02 mbr.bin", "syslinux", header("mbr_syslinux.h"), 440, []),
    ("Syslinux 6.02 gptmbr.bin", "syslinux", header("mbr_gpt_syslinux.h"), 440, []),
    ("ReactOS", "other", header("mbr_reactos.h"), 267, []),
    ("KolibriOS", "other", header("mbr_kolibri.h"), 440, []),
    ("Rufus", "other", header("mbr_rufus.h"), 440, []),
    ("Rufus (with message)", "other", header("mbr_msg_rufus.h"), 440, []),
]
seen = {}
for name, fam, data, n, masks in rows:
    d = digest(data, n, masks)
    if d in seen:
        print("// duplicate of", seen[d], ":", name, file=sys.stderr)
        continue
    seen[d] = name
    m = ", ".join("BootCodeMask{0x%X, 0x%X}" % ab for ab in masks)
    full = ""
    if n < 440 and fam == "windows":
        full = digest(data, 440, [])
    print('    {"%s", BootCodeFamily::%s, %d, {%s}, "%s", "%s"},' % (name, fam, n, m, d, full))
