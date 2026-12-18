# Volume resize

`deckcast/fs/volume_resize.hpp` makes a volume larger (grow) or smaller (shrink) in place. It does the work of fatresize, ntfsresize, resize2fs and xfs_growfs for a partition editor. The overview of the module is in [fs.md](fs.md). The changes of each file system, the design, the tests and the benchmarks are in [fs-resize-details.md](fs-resize-details.md).

| File system | Grow | Shrink | Conditions |
| --- | --- | --- | --- |
| FAT12, FAT16, FAT32 | Yes | Yes | The FAT type does not change. |
| exFAT | Yes | Yes | One FAT only. |
| NTFS | Yes | Yes | Clean volume, no bad clusters. |
| ext2, ext3, ext4 | Yes | Yes | Clean volume, no orphan inodes, no bigalloc. |
| XFS | Yes | No | Clean internal log. XFS cannot become smaller. |
| HFS+, HFSX | Yes | Yes | Clean volume, empty journal. The journal does not move. |
| Linux swap | Yes | Yes | Version 1 ("SWAPSPACE2"). |

## Use

1. Call `volume_resize_limits()` to get the smallest and the largest size of the volume.
2. To grow: make the partition larger first, then call `resize_volume()` with the new size.
3. To shrink: call `resize_volume()` with the new size first, then make the partition smaller.

The volume keeps its first sector. A shrink moves the data after the new end to free space before it. Then it changes each reference to this data.

The resize does not use a journal. If it stops (a cancel during a move of the data area, an error of the drive, a power cut), the volume can be damaged. Tell the user to make a copy of the data first. The cancel flag stops a shrink only while the data is copied. At that time, nothing points to the new places, so the volume stays valid.
