# dc_fs: consistency checks of volumes

This file gives the overview of `deckcast/fs/volume_check.hpp`. The finding codes are in [fs-check-details.md](fs-check-details.md) (all file systems and NTFS) [fs-check-fat.md](fs-check-fat.md) (FAT and exFAT), [fs-check-ext.md](fs-check-ext.md) (ext2, ext3 and ext4) and [fs-check-hfs.md](fs-check-hfs.md) (HFS, HFS+ and HFSX). The overview of `dc_fs` is in [fs.md](fs.md). The repair of FAT, exFAT, ext, HFS+, HFSX and NTFS volumes is in [fs-repair.md](fs-repair.md).

`check_volume()` checks the structures of a file system, as fsck and chkdsk do. The check only reads: it is safe on evidence and on a volume that another program uses. It gives a `ConsistencyReport` with findings. The findings have the same levels as the partition report (`info`, `warning`, `problem`) and a stable code, for example `cross-link` or `index-order`.

File systems with a checker: NTFS, FAT12, FAT16, FAT32, exFAT, ext2, ext3, ext4, HFS, HFS+ and HFSX.

## Use

```cpp
dc::fs::CheckOptions options;
options.progress = [](dc::f64 done) { /* 0 to 1 */ };
auto report = dc::fs::check_volume(source, options);  // A BlockSource of the volume.
if (report.ok() && !report.value().clean()) {
    std::puts(dc::fs::consistency_report_text(report.value()).c_str());
}
```

- `clean()` is true when the check found no problem. Warnings and info can be there.
- `counts` gives the number of findings of each code. The report keeps at most `max_findings_per_code` findings of each code, so that a badly damaged volume does not give millions of lines.
- `deep` also expands each compression unit of each compressed file. It reads all compressed data.
- `forensic` (on by default) adds the date checks, for example a creation date in `$STANDARD_INFORMATION` that is earlier than the date in `$FILE_NAME`.
- `cancel` stops the check. The report then has the findings until that point and `cancelled` is true.
- `consistency_report_text()` and `consistency_report_json()` give the report for a person and for a program.

The command line tool `dc_disc_image check IMAGE [--json] [--deep] [--partition N]` checks a volume image or a partition of a disk image. Its exit code is 0 for a clean volume and 4 for a volume with problems.

## Design

Each checker is a subclass of `detail::VolumeChecker` (`src/volume_checker.hpp`). The base class keeps the findings and the counts, the progress and the cancel, and an `ExtentLedger`:

1. The checker adds each run of clusters of each file to the ledger, with the file as its owner.
2. The ledger sorts the runs once. One pass then finds the clusters that two files use (cross-links) and the used ranges.
3. `check_allocation()` compares the used ranges with the allocation bitmap of the volume, 64 bits at a time. Used clusters that the bitmap gives as free are a problem: a new file can overwrite them. Clusters that the bitmap gives as used and no file uses are lost clusters (a warning).

The ledger does not keep a bit for each cluster of the volume, so its memory follows the number of runs, not the size of the volume.

The FAT and exFAT checkers share a second base class, `detail::FatTableChecker` (`src/fat_checker.hpp`). It reads the FAT into memory, compares its copies, follows the cluster chains (the cycle search of Brent finds a loop without memory for each cluster) and compares each chain with the size of its file.

## The NTFS checker

The NTFS checker (`src/ntfs_checker.hpp`) runs the passes of the open-source NTFS checkers, in their order:

1. The boot sector and its backup, the runs of `$MFT`, and the sizes of `$MFT` and of its bitmap.
2. Each MFT record: the signature, the update sequence array (a record that was not written in full), the header and each attribute.
3. The system files: `$MFTMirr`, `$Volume`, `$AttrDef`, `$LogFile` and `$UpCase`.
4. Each index from the root, with one B+ tree walker for the `$I30` folder indexes and the view indexes.
5. `$Secure`, the files of `$Extend`, and the records that no index reaches.
6. The clusters of all files against `$Bitmap`.

The tests damage volumes in known ways (`tests/volume_check_test.cpp`). CI also checks volumes that mkntfs and ntfs-3g write (`tools/ntfs_fsck_check.py`) and the volume of the NTFS writer after Windows mounted it and chkdsk passed it. The repair of each code is in [fs-repair-ntfs.md](fs-repair-ntfs.md).

## The FAT and exFAT checkers

The passes follow fsck.fat and fsck.exfat:

1. The boot sector and its backup (FAT32: also FSInfo; exFAT: the checksums of both boot regions).
2. The FAT: its copies, the media entry, the clean shutdown bits and each value.
3. Each folder from the root. FAT: the "." and ".." records, the long name records and their checksum, the short names, the volume label. exFAT: the allocation bitmap and the up-case table in the root folder, then the checksum, the name hash and the sizes of each entry set.
4. The chain (or the run) of each file and folder against its size.
5. The clusters of all files against the FAT (FAT) or the allocation bitmap (exFAT).

The tests damage volumes of the DeckCast writers in known ways (`tests/fat_check_test.cpp`), and the writer tests check each volume that they write. CI makes volumes with mkfs.fat and mtools, and with mkfs.exfat and the exFAT driver of Linux (`tools/fat_fsck_check.py`). The check and fsck.fat or fsck.exfat must both give each volume as clean, and both must find each kind of damage.

## The ext checker

The ext checker (`src/ext_checker.hpp`) runs the passes of e2fsck, in their order:

1. The superblock, the group descriptors and their checksums, the bitmaps, and the orphan list.
2. Pass 1: each inode in the inode tables (checksum, mode, extent tree or block pointers, `i_blocks`, extended attribute block). The blocks of each inode go to the ledger. Then the journal superblock.
3. Pass 2: each block of each folder (checksum, entries, names, the inodes that they name, the file types).
4. Pass 3: the walk of the folders from the root.
5. Pass 4: the link count of each inode against the entries that name it.
6. Pass 5: the blocks of all inodes against the block bitmaps, and the counts of each group.

The tests make volumes with mke2fs and damage them with debugfs (`tests/ext_check_test.cpp`). The resize test also checks each volume that it shrinks and grows. CI also fills volumes with the ext4 driver of Linux (`tools/ext_fsck_check.py`); the check and e2fsck must both give each volume as clean, and both must find each kind of damage.

## The HFS and HFS+ checkers

HFS and HFS+ keep their metadata in B-trees with the same node layout, so both checkers are subclasses of `detail::HfsTreeChecker` (`src/hfs_checker.hpp`). The base class checks each B-tree (nodes, key order, index keys, sibling links, node map), the forks with their overflow extents, the catalog hierarchy and the bitmap. The subclasses give the key order and decode the records. The phases follow fsck_hfs:

1. The volume header (HFS: the master directory block), its backup and the journal header.
2. The extents overflow file.
3. The catalog file: each record, and the forks of each file.
4. HFS+: the hard links against the inodes of the private folders.
5. The catalog hierarchy: the threads, the parents, the folder valences, the loops and the counts.
6. HFS+: the attributes file and its forks.
7. The bitmap against the blocks of all forks.

The tests use volumes of mkfs.hfsplus, of hfsutils and of the HFS+ test writer, and damage them in known ways (`tests/hfs_check_test.cpp`); fsck.hfsplus must agree. The HFS+ resize test also checks each volume that it shrinks and grows. CI (`tools/hfs_fsck_check.py`) compares the check with fsck_hfs on Linux, and on macOS with volumes that hdiutil writes.

## Speed

`BM_NtfsCheck`, `BM_FatCheck` (FAT32) and `BM_ExfatCheck` check a volume of 1000 files in 20 folders and one file of 32 MiB. A FAT check reads the whole FAT into memory (4 bytes for each cluster on FAT32 and exFAT). `BM_ExtCheck` checks an ext4 volume of 128 MiB with 3008 files in 30 folders (1.9 ms). `BM_HfsPlusCheck` checks an HFS+ volume with 2000 files in 20 folders and a file with 4096 extents (2.0 ms). `BM_ExtentLedger` sorts one million runs and finds the overlaps. `BM_BitmapRuns` compares the bitmap of a volume of 2^28 clusters.
