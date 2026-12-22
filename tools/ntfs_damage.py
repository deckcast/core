#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Damages the NTFS volume of an image file in place, in ways that a check must find and a repair must correct.

The name of each kind of damage is the finding code that "dc_disc_image check"
must give for it. The script reads only the structures of the volume, so it
works for the volumes of each program. The checks of CI use it on Linux
(tools/ntfs_fsck_check.py) and on Windows (the chkdsk step).

Usage: ntfs_damage.py --list
       ntfs_damage.py IMAGE KIND [OFFSET]

OFFSET is the byte offset of the volume in the image (0 when it is not given).
Exit code 3: the volume has no structure for this kind of damage.
"""

import pathlib
import struct
import sys

STRIDE = 512
MFT, MIRROR, ATTRDEF, BITMAP, SECURE = 0, 1, 4, 6, 9
FILE_NAME, DATA, INDEX_ROOT, INDEX_ALLOCATION, BITS, END = 0x30, 0x80, 0x90, 0xA0, 0xB0, 0xFFFFFFFF


class NtfsImage:
    """The structures of an NTFS volume in an image file that is open for changes."""

    def __init__(self, file, offset: int = 0) -> None:
        """Reads the boot sector and the runs of $MFT.

        file: the image, open for reading and writing. offset: the byte offset of the volume.
        """
        self.file = file
        self.offset = offset
        boot = self.read(0, STRIDE)
        sector = struct.unpack_from("<H", boot, 11)[0]
        self.cluster = sector * boot[13]
        self.volume_bytes = struct.unpack_from("<Q", boot, 0x28)[0] * sector
        raw = struct.unpack_from("<b", boot, 0x40)[0]
        self.record_bytes = raw * self.cluster if raw > 0 else 1 << -raw
        self.mirror = struct.unpack_from("<Q", boot, 0x38)[0] * self.cluster
        self.runs = [(0, struct.unpack_from("<Q", boot, 0x30)[0], 1 << 40)]
        self.runs = self.runs_of(self.record(MFT), DATA)
        self.records = sum(run[2] for run in self.runs) * self.cluster // self.record_bytes

    def read(self, at: int, size: int) -> bytes:
        """Gives the bytes at an offset in the volume."""
        self.file.seek(self.offset + at)
        return self.file.read(size)

    def write(self, at: int, data: bytes) -> None:
        """Writes bytes at an offset in the volume."""
        self.file.seek(self.offset + at)
        self.file.write(data)

    def place(self, runs: list, at: int) -> int:
        """Gives the offset in the volume of a byte of a stream; each run is (first VCN, LCN, clusters)."""
        for vcn, lcn, count in runs:
            if vcn * self.cluster <= at < (vcn + count) * self.cluster:
                return lcn * self.cluster + at - vcn * self.cluster
        raise ValueError(f"byte {at} is outside the stream")

    def record(self, n: int) -> bytearray:
        """Reads an MFT record and undoes its update sequence array."""
        r = bytearray(self.read(self.place(self.runs, n * self.record_bytes), self.record_bytes))
        usa = struct.unpack_from("<H", r, 4)[0]
        if r[:4] == b"FILE":
            for i in range(1, len(r) // STRIDE + 1):
                r[i * STRIDE - 2:i * STRIDE] = r[usa + 2 * i:usa + 2 * i + 2]
        return r

    def write_record(self, n: int, r: bytearray) -> None:
        """Writes an MFT record with its update sequence array, and its copy in $MFTMirr."""
        r = bytearray(r)
        usa = struct.unpack_from("<H", r, 4)[0]
        for i in range(1, len(r) // STRIDE + 1):
            r[usa + 2 * i:usa + 2 * i + 2] = r[i * STRIDE - 2:i * STRIDE]
            r[i * STRIDE - 2:i * STRIDE] = r[usa:usa + 2]
        self.write(self.place(self.runs, n * self.record_bytes), r)
        if n < 4:
            self.write(self.mirror + n * self.record_bytes, r)

    @staticmethod
    def attributes(r: bytes):
        """Gives the offset, the type and the name of each attribute of a record."""
        at = struct.unpack_from("<H", r, 0x14)[0]
        while at + 24 <= len(r):
            kind, length = struct.unpack_from("<II", r, at)
            if kind == END or length < 24:
                return
            name_at = at + struct.unpack_from("<H", r, at + 10)[0]
            yield at, kind, bytes(r[name_at:name_at + 2 * r[at + 9]]).decode("utf-16-le", "replace")
            at += length

    def find(self, r: bytes, kind: int, name: str = "") -> int:
        """Gives the offset of an attribute in a record, or 0."""
        return next((at for at, k, n in self.attributes(r) if k == kind and n == name), 0)

    def runs_of(self, r: bytes, kind: int, name: str = "") -> list:
        """Gives the runs (first VCN, LCN, clusters) of a non-resident attribute; it gives none for another one."""
        at = self.find(r, kind, name)
        if at == 0 or r[at + 8] == 0:
            return []
        runs, p, vcn, lcn = [], at + struct.unpack_from("<H", r, at + 32)[0], 0, 0
        while r[p] != 0:
            count_bytes, lcn_bytes = r[p] & 15, r[p] >> 4
            count = int.from_bytes(r[p + 1:p + 1 + count_bytes], "little")
            p += 1 + count_bytes
            if lcn_bytes:
                lcn += int.from_bytes(r[p:p + lcn_bytes], "little", signed=True)
                runs.append((vcn, lcn, count))
            p += lcn_bytes
            vcn += count
        return runs

    def files(self, first: int = 40):
        """Gives the number and the record of each base record in use that has one name, from a first number."""
        for n in range(first, self.records):
            r = self.record(n)
            flags = struct.unpack_from("<H", r, 0x16)[0]
            if r[:4] == b"FILE" and flags & 1 and struct.unpack_from("<Q", r, 0x20)[0] == 0 and self.find(r, FILE_NAME):
                yield n, r, flags & 2 != 0

    def a_file(self) -> tuple:
        """Gives the number and the record of a file near the middle of $MFT."""
        found = next(((n, r) for n, r, folder in self.files(max(40, self.records // 2)) if not folder), None)
        return found or next((n, r) for n, r, folder in self.files() if not folder)

    def largest_folder(self) -> tuple:
        """Gives the number, the record and the index runs of the folder with the most index blocks."""
        found = [(n, r, self.runs_of(r, INDEX_ALLOCATION, "$I30")) for n, r, folder in self.files(24) if folder]
        return max(found, key=lambda f: sum(run[2] for run in f[2]))


def damage(image: NtfsImage, kind: str) -> bool:
    """Makes one kind of damage. Gives False when the volume has no structure for it.

    image: the volume. kind: a name of KINDS.
    """
    n, r = image.a_file()
    at = image.place(image.runs, n * image.record_bytes)
    if kind == "record-torn":
        image.write(at + STRIDE - 2, bytes(b ^ 0xFF for b in image.read(at + STRIDE - 2, 2)))
    elif kind == "record-signature":
        image.write(at, b"XXXX")
    elif kind == "file-name-invalid":
        r[image.find(r, FILE_NAME) + 0x18 + 0x40] = 250
        image.write_record(n, r)
    elif kind == "standard-information-missing":
        return remove(image, n, 0x10, "")
    elif kind == "index-block-signature":
        runs = image.largest_folder()[2]
        if not runs:
            return False
        image.write(image.place(runs, 0), bytes(STRIDE))
    elif kind == "index-root":
        n, r, _ = image.largest_folder()
        root = image.find(r, INDEX_ROOT, "$I30")
        r[root + struct.unpack_from("<H", r, root + 20)[0] + 4] = 9
        image.write_record(n, r)
    elif kind == "cross-link":
        plain = []
        for n, r, folder in image.files():
            runs = image.runs_of(r, DATA)
            # Another run in a compressed file gives data that does not expand: the repair cannot know the correct data.
            if not folder and len(runs) == 1 and runs[0][2] < 1 << 15 and not any(r[image.find(r, DATA) + 12:][:2]):
                plain.append((n, r, runs[0]))
            if len(plain) == 2:
                break
        if len(plain) < 2:
            return False
        n, r, run = plain[1]
        data = image.find(r, DATA)
        p = data + struct.unpack_from("<H", r, data + 32)[0]
        r[p:p + 8] = b"\x42" + struct.pack("<Hi", run[2], plain[0][2][1]) + b"\0"
        image.write_record(n, r)
    elif kind == "bitmap-free-in-use":
        image.write(image.place(image.runs_of(image.record(BITMAP), DATA), 0), bytes(STRIDE))
    elif kind == "mft-bitmap-free-in-use":
        runs = image.runs_of(image.record(MFT), BITS)
        if not runs:
            return False
        image.write(image.place(runs, 0), bytes(16))
    elif kind == "mirror-differs":
        image.write(image.mirror + 3 * image.record_bytes + 300, b"\x5A\xA5")
    elif kind == "boot-backup-differs":
        image.write(image.volume_bytes + 0x48, b"\x5A\xA5\x5A\xA5")
    elif kind == "mft-record-damaged":
        image.write(image.place(image.runs, MFT), bytes(image.record_bytes))
    elif kind == "system-record":
        image.write(image.place(image.runs, ATTRDEF * image.record_bytes), bytes(image.record_bytes))
    elif kind == "secure-sds-hash":
        sds = image.place(image.runs_of(image.record(SECURE), DATA, "$SDS"), 30)
        image.write(sds, bytes([image.read(sds, 1)[0] ^ 1]))
    elif kind == "secure-sds-missing":
        return remove(image, SECURE, DATA, "$SDS")
    else:
        raise ValueError(f"no damage has the name {kind}")
    return True


def remove(image: NtfsImage, n: int, kind: int, name: str) -> bool:
    """Removes an attribute from a record. Gives False when the record does not have it.

    n: the record number. kind and name: the type and the name of the attribute.
    """
    r = image.record(n)
    at = image.find(r, kind, name)
    if at == 0:
        return False
    length = struct.unpack_from("<I", r, at + 4)[0]
    r = r[:at] + r[at + length:] + bytearray(length)
    struct.pack_into("<I", r, 0x18, struct.unpack_from("<I", r, 0x18)[0] - length)
    image.write_record(n, r)
    return True


KINDS = ("record-torn", "record-signature", "file-name-invalid", "standard-information-missing",
         "index-block-signature", "index-root", "cross-link", "bitmap-free-in-use", "mft-bitmap-free-in-use",
         "mirror-differs", "boot-backup-differs", "mft-record-damaged", "system-record", "secure-sds-hash",
         "secure-sds-missing")


def damage_file(path: pathlib.Path, kind: str, offset: int = 0) -> bool:
    """Makes one kind of damage in an image file. Gives False when the volume has no structure for it.

    path: the image. kind: a name of KINDS. offset: the byte offset of the volume.
    """
    with open(path, "r+b") as file:
        return damage(NtfsImage(file, offset), kind)


def main() -> int:
    """Reads the arguments and damages the image."""
    if sys.argv[1:] == ["--list"]:
        print("\n".join(KINDS))
        return 0
    if len(sys.argv) not in (3, 4) or sys.argv[2] not in KINDS:
        print(__doc__)
        return 2
    offset = int(sys.argv[3]) if len(sys.argv) == 4 else 0
    return 0 if damage_file(pathlib.Path(sys.argv[1]), sys.argv[2], offset) else 3


if __name__ == "__main__":
    sys.exit(main())
