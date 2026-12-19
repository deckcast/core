# dc_fs: partitions, formats and partition forensics

This file gives the details of three headers of `dc_fs`. The overview is in [fs.md](fs.md).

- `deckcast/fs/partition_layout.hpp`: change a partition table.
- `deckcast/fs/volume_format.hpp`: put a new file system in a range of a drive.
- `deckcast/fs/partition_report.hpp`: make a forensic report of the partitions of a disk.

Each function works on a `RawDrive` (a USB drive, a memory card, `FileDrive` for an image file, or `MemoryDrive` for the tests) or on a `BlockSource` (for the report, which only reads).

## Change a partition table

`PartitionLayout` is a partition table in memory.

1. Make a new empty table with `PartitionLayout::make()`. Each scheme that `read_partitions()` reads is available: MBR, GPT, the Apple partition map, the BSD disk label, the Sun disk label, the SGI volume header, the Amiga RDB, the Atari AHDI table and the PC-98 table. Or start from the table on the disk: `read_partitions()`, then `PartitionLayout::from_table()`.
2. Change the table: `add()`, `remove()`, `resize()`, `move()` and `update()`. `converted()` gives a copy with another scheme. `set_geometry()` changes the geometry of a scheme with cylinders.
3. Write the table: `write_partition_layout()`. `render_partition_layout()` gives the sectors without a write, for a preview or a test.

Each change checks the rules of the scheme. A change that breaks a rule fails, and the layout does not change.

| Rule | MBR | GPT |
| --- | --- | --- |
| Usable sectors | 1 to the last sector, or to sector 2^32 - 1 | After the primary entry array (34 with 512-byte sectors) to before the backup array |
| Partitions | 4 primary, or 3 primary and logical partitions in one extended partition | 128 |
| Sector numbers | 32 bits | 64 bits |
| Type | The type byte, not 00h and not an extended type | The type GUID |
| Name | None | Up to 36 UTF-16 code units |

The rules of the other labels are in [fs-partition-labels.md](fs-partition-labels.md).

A new partition starts at a whole MiB (`PartitionLayout::alignment()`). The Sun, Amiga and PC-98 labels put partitions on whole cylinders: when a cylinder is not a part of 1 MiB, a new partition starts on a cylinder. A logical MBR or Atari partition also needs the sector before it for its extended record.

Each entry keeps an MBR type byte and a GPT type GUID, and the labels with their own types also keep a type number (`LayoutEntry::type_code`) or a type text (`LayoutEntry::type_id`). `add()`, `update()` and `converted()` fill the types that an entry does not have from the types that it has. Thus a FAT32 partition is 0Ch in an MBR, basic data in a GPT, "MSDOS" in a BSD label, "FAT\1" in an Amiga RDB and "F32" in an Atari table. `PartitionLayout::type_text()` gives the type in the words of the scheme.

The changes touch only the table. The data of a partition does not move. A resize does not make the file system larger or smaller.

The MBR writer keeps the boot code that `TableWriteOptions::boot_code` gives. When it writes an MBR over a GPT, it writes zeros over both GPT headers (`TableWriteOptions::clear_other`), so that no reader finds the old GPT.

The GPT writer writes the protective MBR, the primary header and array at LBA 1 and 2, and the backup array and header at the end of the disk. It calculates the CRC-32 of each header and array. A zero disk GUID or partition GUID gets a new random GUID (version 4).

`sgdisk -v` and `sfdisk -V` found no problem in the tables of the writer (MBR with logical partitions, and GPT). GNU Parted 3.6 reads the tables of each scheme that the writer makes, and the reader reads the tables of each scheme that GNU Parted makes (see `partition_labels_test.cpp`).

`TableWriteOptions::previous` gives the writers the first sectors of the disk before the write (Dub gives 256 KiB). The writers keep what the layout does not have: the boot code of a BSD, Atari or PC-98 disk, the text and the volume name of a Sun label, the boot files of an SGI volume header, the driver list and the boot fields of an Apple map, and the file system drivers and the DOS environments of an Amiga RDB.

## Format a volume

`format_volume()` puts a new, empty file system in a range of a drive. `format_partition()` formats one partition of a layout. It gives the layout entry with the type that fits the file system. Put the entry in the table with `PartitionLayout::update()`, then write the table.

| Kind | Writer | Limits |
| --- | --- | --- |
| FAT32 | `write_fat32()` | 33 MB or more; files smaller than 4 GiB |
| exFAT | The exFAT writer of `volume_format.cpp` | 1 MiB or more |
| NTFS | `write_ntfs()` | 8 MiB or more |

The exFAT writer follows the exFAT specification of Microsoft. It writes:

- The main boot region (sectors 0 to 11) and the backup boot region (sectors 12 to 23), with the boot checksum in sectors 11 and 23.
- One FAT, after the boot regions, at a whole cluster.
- The allocation bitmap, the up-case table and the root directory, each in a cluster chain.
- The up-case table in its compressed form. It has the simple upper case mappings of Unicode, which the NTFS writer also uses.

The default cluster size is the default of Microsoft: 4 KiB up to 256 MB, 32 KiB up to 32 GB, and 128 KiB above. A format writes only the structures of the file system. The free space keeps its old bytes.

`fsck.vfat`, `fsck.exfat` and `ntfsfix` found no problem in the volumes of the three writers.

## Partition forensics

`analyze_partitions()` reads a disk and makes a `PartitionReport`. It does not write.

The report has:

- The MBR: the disk signature, the name of the boot code (see [fs-mbr-view.md](fs-mbr-view.md)), the SHA-256 of the boot code, and each entry with its CHS and LBA values.
- Each extended boot record of the chain.
- Both GPT headers, with the stored and the computed CRC-32 values, and the SHA-256 of each entry array.
- Each partition, with the file system at its start (`probe_volume()`), its alignment, and the slack after its volume.
- A map of the disk: the table sectors, the partitions and the unallocated ranges.
- The volumes that the scan finds in the unallocated space.
- The findings, the most serious first.

### Findings

| Level | Codes | Meaning |
| --- | --- | --- |
| problem | `gpt-primary-header-crc`, `gpt-backup-header-crc`, `gpt-primary-entries-crc`, `gpt-backup-entries-crc`, `gpt-*-my-lba` | A GPT copy is damaged |
| problem | `gpt-copies-differ` | Both GPT copies are valid, but they are not the same |
| problem | `gpt-backup-missing`, `gpt-missing` | A GPT copy is not on the disk |
| problem | `overlap`, `mbr-past-end`, `gpt-past-end`, `gpt-outside-usable`, `gpt-entry-order`, `volume-larger` | The places of the partitions are wrong |
| problem | `mbr-invalid`, `mbr-status`, `ebr-loop`, `ebr-signature`, `ebr-read`, `partition-read` | A table or a partition cannot be read correctly |
| problem | `label-checksum` | The checksum of a BSD, Sun, SGI or Amiga label does not agree with its bytes |
| warning | `hidden-volume` | A volume is in the unallocated space: a deleted or hidden partition |
| warning | `hybrid-mbr`, `gpt-no-protective-mbr`, `gpt-no-protective-entry` | The MBR and the GPT do not agree |
| warning | `gpt-backup-not-at-end`, `gpt-backup-place` | The disk image was copied to a disk of another size |
| warning | `type-mismatch`, `gpt-hidden`, `mbr-hidden` | The type of a partition hides or does not show its file system |
| warning | `backup-boot-differs`, `ntfs-no-backup-room`, `partition-align-4k` | A boot sector copy is different, or a partition is not aligned |
| info | `volume-slack`, `unallocated-data`, `partition-align-1mib`, `partition-empty`, `partition-unknown-fs`, `mbr-chs`, `mbr-copy-protected`, `gpt-revision`, `no-table`, `label` | Facts to know |

### The scan of the unallocated space

The quick scan (the default) reads 4 KiB at these places of each unallocated range:

- The start of the range.
- Each 1 MiB boundary.
- Each multiple of 63 sectors in the first 64 MiB of the range (the old cylinder alignment).

The deep scan (`PartitionScanOptions::deep`) reads all of the unallocated space in chunks of 1 MiB and probes each sector. A volume that the scan already found, or whose serial number is the serial number of a partition, is not given again: it is a backup boot sector.

`probe_volume()` knows FAT12, FAT16, FAT32, exFAT, NTFS, BitLocker, LUKS, XFS, APFS, HFS+, HFSX, ext2, ext3, ext4, Linux swap, ISO 9660 and Btrfs. The scans read 4 KiB at each place, so they do not find ISO 9660 and Btrfs, whose signatures are after 32 KiB. A partition gets the full probe of `kProbeBytes`.

### Output

`partition_report_text()` gives the report for a person. `partition_report_json()` gives the same facts as one JSON object for a program. The GUIDs are text. The digests and the CRC-32 values are hexadecimal.

## Benchmarks

`dc_fs_bench` has these benchmarks:

| Benchmark | What it measures |
| --- | --- |
| `BM_ProbeVolumeRandomSector` | `probe_volume()` on one sector of random bytes: the cost of each sector of the deep scan |
| `BM_PartitionReportScan/0` | The report of a 64 MiB disk of random bytes with the quick scan |
| `BM_PartitionReportScan/1` | The same disk with the deep scan |
| `BM_ReadPartitionTable/N` | `read_partitions()` on a 64 MiB disk of scheme N (0 is no table, which tries each reader) |
| `BM_PartitionLayoutAdd` | 60 `add()` calls and a render of an Amiga layout: the cost of the checks of each change |
| `BM_RawDriveSourceSectorReads` | One-sector reads through the cache of `RawDriveSource`, and from the drive directly |

With `-O2`, `probe_volume()` takes about 23 ns for each sector. The read of the disk takes longer than the probes.

`read_partitions()` reads the first 8 KiB of the disk once and gives these bytes to each label reader. Thus a disk without a table costs five reads (the start of the disk and four places of a GPT header), not one read for each sector that a reader looks at. `validate()` checks the overlaps of neighbours in the order of the disk, so a check of n partitions takes O(n log n) time.
