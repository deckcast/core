# dc_fs: repair of volumes

This file gives the overview of the repair in `deckcast/fs/volume_check.hpp`. The change for each finding code is in [fs-repair-fat.md](fs-repair-fat.md) (FAT12, FAT16, FAT32 and exFAT), [fs-repair-ext.md](fs-repair-ext.md) (ext2, ext3 and ext4), [fs-repair-hfs.md](fs-repair-hfs.md) (HFS+ and HFSX) and [fs-repair-ntfs.md](fs-repair-ntfs.md) (NTFS). The checks are in [fs-check.md](fs-check.md).

`repair_volume()` repairs a volume on a `RawDrive` (a removable drive, an image file through `FileDrive`, or a `MemoryDrive`), as `fsck -a` does. File systems with a repair: FAT12, FAT16, FAT32, exFAT, ext2, ext3, ext4, HFS+, HFSX and NTFS. CI compares the result with other tools: fsck.fat, fsck.exfat, e2fsck, fsck_hfs, the ntfs-3g tools and chkdsk.

## Data loss

A repair writes to the volume. It can cut a file whose clusters are damaged or shared with another file, delete entries that are not valid, clear inodes that are not valid, move files to lost+found (NTFS: `found.000`), and free clusters that no file uses. An application must show `repair_warning_text()` and get a confirmation before it starts a repair. The text starts with "This may cause data loss". The volume must not be mounted during the repair.

## Use

```cpp
dc::fs::RepairOptions options;
options.dry_run = true;  // Plan the changes, write nothing.
auto plan = dc::fs::repair_volume(drive, offset, bytes, options);
// Show plan.value().actions and repair_warning_text(), then get a confirmation.
options.dry_run = false;
auto report = dc::fs::repair_volume(drive, offset, bytes, options);
if (report.ok() && report.value().repaired()) { /* The volume is clean now. */ }
```

- `actions` gives each change: the code of the finding, a text for a person and the byte offset of the structure.
- `before` is the report of the first pass. `after` is the report after the last pass.
- `repaired()` is true when `after` has no problem.
- `repair_report_text()` and `repair_report_json()` give the report for a person and for a program.

The command line tool `dc_disc_image repair IMAGE [--yes] [--dry-run] [--json] [--partition N]` repairs a volume image, or a partition of a disk image, in place. Without `--yes` it writes the warning and stops with exit code 3. `--dry-run` writes the changes that it would make and changes nothing. The exit code is 0 for a clean volume after the repair and 4 for a volume that still has problems.

## Design

The repair is a mode of the checkers, not a second walk of the volume. The same code finds a problem and plans its change, so the check and the repair cannot disagree about the structures.

1. `detail::VolumeChecker` has `enable_repair()`. In the repair mode, a checker calls `fix()` (the action for the report) and `patch()` (the bytes to write) for each finding that it can fix.
2. `patch()` keeps whole sectors in a cache. The reads of the checker see the cache, so two changes of one structure in a pass build on each other.
3. `check_allocation()` calls the virtual functions `on_shared()`, `on_lost()` and `on_free_in_use()` for the ranges that it finds. A subclass overrides them to cut a chain, to free clusters or to set bits of the allocation bitmap.
4. `apply()` writes the changed sectors after the pass. Sectors that follow each other go in one write of up to 1 MiB.
5. `repair_volume()` runs passes until a pass plans no change, at most `max_passes` (8). A change can show a new finding: for example, a chain that the repair cuts gives a file size to fix in the next pass. Then it checks the volume again.

`detail::ExtChecker` keeps the bitmaps, the group descriptors and the superblock in memory and writes the changed parts at the end of the pass, with their checksums. In the repair mode it keeps the place of each block reference (an extent, an extent index or a block pointer), so that it can copy shared blocks and point the reference to the copy, as e2fsck does.

`detail::HfsTreeChecker` keeps a copy of the leaf records of each B-tree. A change to a field of a record writes the field in its node. A change that adds or removes records, or damage to a tree, makes it write the whole B-tree again from its leaf records at the end of the pass. `detail::HfsPlusChecker` keeps the volume header and the allocation file in memory, and the place of each fork, so that it can cut a fork, copy shared blocks and point the extent to the copy, as fsck_hfs does.

`detail::FatTableChecker` keeps the FAT changes in memory and writes the changed FAT sectors to each FAT copy at the end of the pass. It keeps the entry of each file (the places of its records), so that a repair of a chain can change the first cluster and the size of the entry. The subclasses give the form of the entry: `FatChecker::set_entry()` writes a short record, and `ExfatChecker::set_entry()` writes the Stream Extension entry and the set checksum.

`detail::NtfsChecker` keeps the records, the names and the runs of the volume, and makes a damaged index again at the end of the pass. See the design part of [fs-repair-ntfs.md](fs-repair-ntfs.md).

`copy_later()` and `fill_later()` plan a copy or a fill of clusters. `apply()` does it before it writes the changed sectors, so that a copy reads the old data. `find_free_run()` finds free clusters in a bitmap for all the checkers.

## Tests and CI

- `tests/fat_check_test.cpp` damages FAT12, FAT32 and exFAT volumes in known ways. The repair of each damage must give a clean volume with no warning, a second repair must change nothing, a dry run must write nothing, and a file that the damage does not touch must keep its data. Random damage must not stop the repair.
- `tools/fat_fsck_check.py` (CI, Linux) damages volumes that mkfs.fat, mtools, mkfs.exfat and the exFAT driver of Linux made. After `dc_disc_image repair --yes`, fsck.fat -n and fsck.exfat -n must give each volume as clean.
- `tests/ext_check_test.cpp` damages ext4 volumes of mke2fs (with an htree folder from `e2fsck -D`) in 33 known ways, and ext2, ext3, ext4 with blocks of 1024 bytes and ext4 without metadata checksums in other ways. After each repair, the check and `e2fsck -fn` must both give a clean volume. Random damage must not stop the repair, and a repair that ends clean must give a volume that e2fsck also gives as clean.
- `tools/ext_fsck_check.py` (CI, Linux) damages volumes that the ext4 driver of Linux filled. After `dc_disc_image repair --yes`, `e2fsck -fn` must give each volume as clean.
- `tests/hfs_check_test.cpp` damages HFS+, HFSX and HFS+ volumes with blocks of 512 bytes of mkfs.hfsplus in 32 known ways, and catalogs with index nodes in other ways. After each repair, the check and `fsck.hfsplus -fn` must both give a clean volume. A repair that ends clean after random damage must give a volume that fsck.hfsplus also gives as clean.
- `tools/hfs_fsck_check.py` (CI, Linux and macOS) damages HFS+ volumes of mkfs.hfsplus or hdiutil. After `dc_disc_image repair --yes`, fsck_hfs -fn must give each volume as clean.
- `tests/ntfs_repair_test.cpp` damages NTFS volumes with clusters of 512 and 4096 bytes in more than 100 known ways: each kind of record, attribute, list, index and system file, and clusters that two files use. After each repair, the check must give a clean volume with no warning, a second repair must change nothing, and the files that the damage does not touch must keep their data. Volumes with random damage must also become clean. `DC_NTFS_REPAIR_DIR` saves the repaired volumes for a check with other tools, and `DC_NTFS_REPAIR_FIRST` and `DC_NTFS_REPAIR_ROUNDS` give other random damage.
- `tools/ntfs_fsck_check.py` (CI, Linux) damages volumes that mkntfs made and ntfs-3g filled, in the ways of `tools/ntfs_damage.py`. After `dc_disc_image repair --yes`, `ntfsresize --info` and `ntfsfix -n` must accept each volume, and ntfs-3g must read each file.
- The Windows job of CI makes the same damage on a VHD of the NTFS writer. After the repair, Windows attaches the VHD, and `chkdsk` must find no problem.
- `BM_FatRepair`, `BM_ExfatRepair`, `BM_ExtRepair`, `BM_HfsPlusRepair` and `BM_NtfsRepair` time a repair that writes a whole FAT copy, a whole allocation bitmap, a whole block bitmap, a whole catalog B-tree, and the damaged headers of a third of the MFT records.
