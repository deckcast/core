# Volume resize: details

This file gives the details of [fs-resize.md](fs-resize.md).

## What changes

| File system | Changes |
| --- | --- |
| FAT12, FAT16, FAT32 | The clusters, the FAT entries that point to them, the first cluster of each directory entry (also `.` and `..`), the root cluster of FAT32, the FAT size, the sectors of the boot sector and of its FAT32 backup, and the free count of FSInfo (set to "not known"). A larger FAT moves the root folder of FAT12 and FAT16 and the data area. The FAT type does not change: the cluster count stays in the range of the type. |
| exFAT | The clusters, the FAT chains, the first cluster of each stream (a contiguous file that the move breaks gets a FAT chain), the allocation bitmap (its size and its clusters), the root folder, the FAT size (a larger FAT moves the cluster heap by whole clusters), and both boot regions with their checksums. Only volumes with one FAT. |
| NTFS | The runs of each non-resident attribute of each file record, the places of `$MFT` and `$MFTMirr` in the boot sector, `$Bitmap` (its size and its clusters; the bits after the last cluster are set), the `$Bad` stream of `$BadClus`, `$MFTMirr`, the boot sector and its backup at the last sector of the new size. `$LogFile` is filled with FFh, as ntfsresize does. Only clean volumes: a volume with the dirty flag, bad clusters or an attribute list in `$MFT` is refused. |
| ext2, ext3, ext4 | A grow adds block groups and uses the reserved GDT blocks. A shrink removes the last block groups. The used blocks after the new end move to free blocks before it, and the inodes of the removed groups get free inode numbers. The extent trees (a full root becomes one level deeper), the indirect blocks, the extended attribute blocks, the directory entries, the orphan file and the inode numbers in the superblock change. The checksums of `metadata_csum` and `gdt_csum` are written again. The resize inode is made again, and each superblock and group descriptor copy is written. Only clean volumes without bigalloc, `sparse_super2` or orphan inodes. |
| XFS | Grow only, as xfs_growfs does it. The last allocation group becomes full size: its AGF, its AGI and its free space B+trees get the new blocks. New allocation groups get their headers (superblock copy, AGF, AGI, AGFL) and the roots of their B+trees, also the reverse map and the reference count trees, with CRCs on version 5. Then the superblock goes to each allocation group. Only volumes with a clean internal log (the last log record is an unmount record). A short last allocation group with free space B+trees of more than one block cannot grow. |
| HFS+, HFSX | A grow makes the allocation file larger when its bits do not cover the new blocks. A shrink moves the used blocks after the new end to free blocks before it and changes each extent record: the five special files of the volume header, the extents overflow file, the forks of the catalog file records and the fork records of the attributes file. A fork that needs more than eight extents in one record stops the shrink. Both write the volume header and the alternate volume header 1024 bytes before the new end. Only unmounted, consistent volumes with an empty journal. The journal and its info block do not move. |
| Linux swap | The last page in the header, and the bad pages after the new end go out of the list. The data of a swap area is not kept after a reboot. |

## Design

`ClusterResizer` (`src/volume_resize_internal.hpp`) has the steps that all file systems share: the map of the used clusters (`ClusterMap`), the plan of the moves (`plan_moves()`: each used cluster after the new end goes to the lowest free cluster before it, and runs join), the copy of the moves, the move of the data area to a later place (`shift_clusters()`: the last run first), the write of bytes that do not start or end on a sector (`patch_at()`), the checks of the size, the progress and the cancel. Each file system is one subclass: `FatResizer`, `ExfatResizer`, `NtfsResizer`, `ExtResizer`, `XfsResizer`, `HfsPlusResizer` and `SwapResizer`. Each reads its structures in `load()`, gives `limits()`, and changes the references in `apply()`. `ClusterRemap` gives the new place of a cluster, and splits a run at the edges of the moves (for the NTFS runs, the ext extents and the HFS+ extents). A resizer without a full map of the blocks (XFS) gives its free blocks with `free_clusters()`.

The NTFS record helpers (the update sequence array and the run lists) are in `src/ntfs_blocks.hpp`, which the NTFS writer and reader also use. `NtfsMft` (`src/ntfs_records.hpp`) reads and writes the records of `$MFT`; the NTFS volume writer uses it too. The ext offsets and checksums are in `src/ext_meta.hpp`.

## Tests

`volume_resize_test.cpp` shrinks and grows FAT32 (with a larger FAT on the grow), FAT12 (with a larger FAT that moves the root folder), exFAT (a contiguous file, a file with a FAT chain and a folder near the end) and NTFS (a file moved near the end). After each step, the files read the same. With `DC_KEEP_RESIZE` set to a folder, the test writes the images there. These images were checked:

- `fsck.vfat -n`: no errors.
- `fsck.exfat -n`: no errors of the bitmap or the FAT. It reports only the name hashes of the test entries, which the test helper does not set.
- `ntfsfix -n` and `ntfsresize -i -f -n`: no errors.

The tests of the other file systems use the tools of Linux. Without the tools (and on Windows), the tests are skipped.

- ext: `mkfs.ext4` makes ext4 (4 KiB and 1 KiB blocks, without `metadata_csum`), ext3 and ext2. `debugfs` puts files in the last groups. Each volume shrinks to its smallest size and grows to 96 MiB. `e2fsck -fn` finds no errors, and `debugfs` reads the same files.
- XFS: `mkfs.xfs` makes version 5 (all B+trees), version 4, 1 KiB blocks, 4 KiB sectors and version 5 without the optional B+trees, each with a short last allocation group and files. Each volume grows in its last group, then to 1 GiB. `xfs_repair -n` finds no errors. A volume without an unmount record in its log is refused.
- HFS+: `mkfs.hfsplus` makes journaled HFS+, HFSX, HFS+ without a journal and HFS+ with 8 KiB blocks. The test adds files near the end (`add_hfsplus_files()` in `hfsplus_image.hpp`). Each volume shrinks to its smallest size and grows to 96 MiB. `fsck.hfsplus -fn` finds no errors, and the HFS+ reader reads the same files. A volume that was not unmounted cleanly is refused.
- Linux swap: an area of 16 MiB grows to 32 MiB and the header has the new last page.

`ResizesAnImageFile` resizes an image file from `DC_RESIZE_IMAGE`, `DC_RESIZE_FROM` and `DC_RESIZE_TO` (`min` for the smallest size). With it, volumes of mkfs.vfat (FAT16), mkfs.exfat and mkntfs (with files from ntfscp; the shrink moved `$MFTMirr` and `$LogFile` from the middle of the volume) were shrunk and grown. The checks above found no errors, and `ntfscat` gave the same files.

## Benchmarks

`dc_fs_bench` measures:

- `BM_FatShrink`: 128 MiB to 72 MiB. About 35 MiB of clusters move and 1021 directory entries change.
- `BM_FatGrowWithLargerFat`: 64 MiB to 128 MiB with 512-byte clusters. The FAT becomes larger and 32 MiB of data move.
- `BM_ExtShrink`: an ext4 volume of 64 MiB with 24 files of 1 MiB in its last groups shrinks to its smallest size. It needs `mkfs.ext4` and `debugfs`.
- `BM_HfsPlusShrink`: an HFS+ volume of 64 MiB with 8 files near the end shrinks to its smallest size. It needs `mkfs.hfsplus`.

Most of the time is the copy of the data. An XFS grow and a swap resize write only headers, so they have no benchmark.
