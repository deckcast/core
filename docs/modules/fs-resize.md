# Volume resize

`deckcast/fs/volume_resize.hpp` makes a FAT12, FAT16, FAT32, exFAT or NTFS volume larger (grow) or smaller (shrink) in place. It does the work of fatresize and ntfsresize for a partition editor. The overview of the module is in [fs.md](fs.md).

## Use

1. Call `volume_resize_limits()` to get the smallest and the largest size of the volume.
2. To grow: make the partition larger first, then call `resize_volume()` with the new size.
3. To shrink: call `resize_volume()` with the new size first, then make the partition smaller.

The volume keeps its first sector. A shrink moves the data of the clusters after the new end to free clusters before it. Then it changes each reference to these clusters.

The resize does not use a journal. If it stops (a cancel during a move of the data area, an error of the drive, a power cut), the volume can be damaged. Tell the user to make a copy of the data first. The cancel flag stops a shrink only while the data is copied. At that time, nothing points to the new places, so the volume stays valid.

## What changes

| File system | Changes |
| --- | --- |
| FAT12, FAT16, FAT32 | The clusters, the FAT entries that point to them, the first cluster of each directory entry (also `.` and `..`), the root cluster of FAT32, the FAT size, the sectors of the boot sector and of its FAT32 backup, and the free count of FSInfo (set to "not known"). A larger FAT moves the root folder of FAT12 and FAT16 and the data area. The FAT type does not change: the cluster count stays in the range of the type. |
| exFAT | The clusters, the FAT chains, the first cluster of each stream (a contiguous file that the move breaks gets a FAT chain), the allocation bitmap (its size and its clusters), the root folder, the FAT size (a larger FAT moves the cluster heap by whole clusters), and both boot regions with their checksums. Only volumes with one FAT. |
| NTFS | The runs of each non-resident attribute of each file record, the places of `$MFT` and `$MFTMirr` in the boot sector, `$Bitmap` (its size and its clusters; the bits after the last cluster are set), the `$Bad` stream of `$BadClus`, `$MFTMirr`, the boot sector and its backup at the last sector of the new size. `$LogFile` is filled with FFh, as ntfsresize does. Only clean volumes: a volume with the dirty flag, bad clusters or an attribute list in `$MFT` is refused. |

## Design

`ClusterResizer` (`src/volume_resize_internal.hpp`) has the steps that the three file systems share: the map of the used clusters (`ClusterMap`), the plan of the moves (`plan_moves()`: each used cluster after the new end goes to the lowest free cluster before it, and runs join), the copy of the moves, the move of the data area to a later place (`shift_clusters()`: the last run first), the checks of the size, the progress and the cancel. `FatResizer`, `ExfatResizer` and `NtfsResizer` read their structures in `load()`, give `limits()`, and change the references in `apply()`. `ClusterRemap` gives the new place of a cluster, and splits a run at the edges of the moves (for the NTFS runs).

The NTFS record helpers (the update sequence array and the run lists) are in `src/ntfs_blocks.hpp`, which the NTFS writer and reader also use.

## Tests

`volume_resize_test.cpp` shrinks and grows FAT32 (with a larger FAT on the grow), FAT12 (with a larger FAT that moves the root folder), exFAT (a contiguous file, a file with a FAT chain and a folder near the end) and NTFS (a file moved near the end). After each step, the files read the same. With `DC_KEEP_RESIZE` set to a folder, the test writes the images there. These images were checked:

- `fsck.vfat -n`: no errors.
- `fsck.exfat -n`: no errors of the bitmap or the FAT. It reports only the name hashes of the test entries, which the test helper does not set.
- `ntfsfix -n` and `ntfsresize -i -f -n`: no errors.

`ResizesAnImageFile` resizes an image file from `DC_RESIZE_IMAGE`, `DC_RESIZE_FROM` and `DC_RESIZE_TO`. With it, volumes of mkfs.vfat (FAT16), mkfs.exfat and mkntfs (with files from ntfscp; the shrink moved `$MFTMirr` and `$LogFile` from the middle of the volume) were shrunk and grown. The checks above found no errors, and `ntfscat` gave the same files.

## Benchmarks

`dc_fs_bench` measures `BM_FatShrink` (128 MiB to 72 MiB: about 35 MiB of clusters move and 1021 directory entries change) and `BM_FatGrowWithLargerFat` (64 MiB to 128 MiB with 512-byte clusters: the FAT becomes larger and 32 MiB of data move). Most of the time is the copy of the data.
