# dc_fs: the partition table labels

This file gives the rules of each partition table scheme of `deckcast/fs/partition.hpp` and `deckcast/fs/partition_layout.hpp`. The overview is in [fs-partitions.md](fs-partitions.md).

The schemes are the labels that GNU Parted offers. The layouts come from the system headers and agree with GNU Parted 3.6, which the tests use as a reference. The code is in `libs/fs/src/labels/`: one file for each label, with a reader and a subclass of `TableScheme`.

## Rules of each scheme

| Scheme | Where | Partitions | Numbers | Places | Type | Name |
| --- | --- | --- | --- | --- | --- | --- |
| MBR | Sector 0, and an extended boot record before each logical partition | 4 primary, or 3 primary and logical | 1 to 4, logical 5 and up | 32-bit sectors | Type byte | None |
| GPT | Sectors 0 to 33 and the last 33 sectors | 128 | 1 to 128 | 64-bit sectors | Type GUID | 36 UTF-16 units |
| Apple partition map | Block 0 (driver descriptor map) and blocks 1 to 63 (map) | 62 | 2 to 63 (1 is the map) | 32-bit blocks, from block 64 | Type text, for example `Apple_HFS` | 31 bytes |
| BSD disk label | Byte 64 of sector 0 (GNU Parted, Alpha), or sector 1 (i386) | 16 | 1 to 16 (slots 'a' to 'p') | 32-bit sectors | File system type, for example 7 (4.2BSD) | None |
| Sun disk label | Sector 0 | 7 | 1 to 8; 3 is the whole disk | Start on a cylinder, 32-bit size | Tag, for example 83h (Linux) | None |
| SGI volume header | Sector 0 | 14 | 1 to 16; 9 is the volume header, 11 is the whole volume | 32-bit sectors, after the volume header | Type, for example 10 (XFS) | None |
| Amiga RDB | One of blocks 0 to 15, and partition blocks after it | 128 | 1 to 128, in the order of the list | Whole cylinders, after the RDB blocks | DOS type, for example `DOS\3` | 31 bytes (device name) |
| Atari AHDI | Sector 0, the bad sector list, and an extended root sector before each logical partition | 4 primary, 8 more ICD, or 3 primary and logical (XGM) | 1 to 4, ICD 5 to 12, logical 5 and up | 31-bit sectors | Three letters, for example `BGM` | None |
| PC-98 | Sectors 0 (IPL) and 1 (table) | 16 | 1 to 16 | Whole cylinders, from cylinder 1 | System bytes, for example 2061h (FAT32) | 16 bytes |

## Geometry

The Sun, Amiga and PC-98 labels place partitions on cylinders. A new table gets the first of these geometries (heads x sectors of a track) that the label can keep with few enough cylinders: 4 x 32 (the geometry that GNU Parted gives an image file), 16 x 32, 64 x 32, 128 x 64, 128 x 128 and 255 x 255. `PartitionLayout::set_geometry()` sets another geometry, for example the geometry of the drive.

The Sun label and the Amiga RDB keep their geometry, and `from_table()` uses it. The PC-98 table keeps none: the reader takes the geometry from the end head and sector of an entry, which the writer gives. GNU Parted writes zeros there and uses the geometry of the device, so the reader uses the geometry of a new table for such a disk. That is the geometry of GNU Parted for an image file of up to 4 GiB.

## Checksums

| Scheme | Checksum | When it is wrong |
| --- | --- | --- |
| BSD | XOR of the 16-bit words of the label (BSD covers the partitions; GNU Parted covers 15 words fewer). The writer also gives the Alpha boot block checksum | `PartitionTable::checksum_ok` is false |
| Sun | XOR of all 16-bit words is 0 | The reader accepts the label only when the VTOC sanity number is correct |
| SGI | The sum of all 32-bit words is 0 | `checksum_ok` is false |
| Amiga | The sum of the first 64 32-bit words of each block is 0 | The reader does not take an RDB with a bad checksum; a bad partition block makes `checksum_ok` false |
| Atari | The sum of the 16-bit words of a bootable root sector is 1234h | The writer keeps the boot state of the root sector |

`analyze_partitions()` gives the finding `label-checksum` when `checksum_ok` is false.

## Detection order

`read_partitions()` tries the readers in this order: GPT, Apple, SGI, Sun, BSD, Amiga, PC-98, MBR, Atari. The labels with a magic number come before the MBR, because a PC-98 IPL also ends with AA55h. The Atari root sector has no magic number, so it comes last, and the reader checks it as strictly as GNU Parted does: the disk size, the bad sector list and each entry must be correct. A sector with a DOS boot jump and AA55h is not an Atari root sector.

## Reserved partitions

Some labels keep a partition for themselves: the map of the Apple partition map, and the volume header of the SGI label. The reader gives them with `Partition::reserved`. `from_table()` leaves them out, and the writer makes them again. The whole disk slots of the Sun and SGI labels and the raw slot 'c' of a BSD label are not given.
