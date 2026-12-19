// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Makes a FAT12, FAT16, FAT32, exFAT, NTFS, ext2, ext3, ext4, HFS+ or HFSX volume or a Linux swap area larger (grow)
/// or smaller (shrink) in place, as GNU GParted does with fatresize, ntfsresize, resize2fs and xfs_growfs. An XFS
/// volume can only grow.
///
/// The volume keeps its first sector. A grow uses the new sectors after the end of the volume: give the partition its
/// new size first. A shrink moves the data of the clusters after the new end to free clusters before it, and changes
/// each reference to them. Then the partition can become smaller. The resize does not use a journal: when it stops
/// (a cancel, an error of the drive, a power cut), the volume can be damaged. Make a copy of the data first.
///
/// What each file system changes:
/// - FAT12, FAT16, FAT32: the clusters, the FAT entries that point to them, the first cluster of each directory entry
///   (also "." and ".."), the root cluster of FAT32, the size of the FAT (a larger FAT moves the data area), the
///   sectors of the boot sector and its FAT32 backup, and the free count of FSInfo. The FAT type does not change: the
///   cluster count stays in the range of the type.
/// - exFAT: the clusters, the FAT chains, the first cluster of each stream (a contiguous file that the move breaks
///   gets a FAT chain), the allocation bitmap (its size and its clusters), the root directory, the size of the FAT,
///   both boot regions with their checksums. Only volumes with one FAT.
/// - NTFS: the runs of each non-resident attribute of each file record, the place of $MFT and $MFTMirr in the boot
///   sector, $Bitmap (its size and its clusters), the $Bad stream of $BadClus, the boot sector and its backup at the
///   last sector. $LogFile is reset. Only clean volumes (the dirty flag of $Volume is off).
/// - ext2, ext3, ext4: the blocks and the inodes after the new end move (extent trees, indirect blocks, directory
///   entries and the checksums of metadata_csum change), the block groups, the reserved GDT blocks and the resize
///   inode, the bitmaps and each superblock and group descriptor copy. Only clean volumes without bigalloc.
/// - XFS (grow only): the last allocation group becomes full size and new allocation groups follow, as xfs_growfs
///   makes them. Only volumes with a clean internal log.
/// - HFS+, HFSX: the blocks after the new end move, each extent record changes (volume header, extents overflow
///   file, catalog file, attributes file), the allocation file and both volume headers. Only clean volumes with an
///   empty journal; the journal does not move.
/// - Linux swap: the last page of the header and the list of bad pages.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/removable_drive.hpp>

#include <atomic>
#include <functional>
#include <string>

namespace dc::fs {

/// The sizes that a resize allows for a volume.
struct ResizeLimits {
    std::string file_system;  ///< "FAT32", "exFAT", "NTFS", "ext4", "XFS", "HFS+", "Linux swap" and so on.
    u64 bytes{0};             ///< The bytes of the volume now.
    u64 min_bytes{0};         ///< The smallest size: the used clusters, the structures and the limits of the type.
    u64 max_bytes{0};         ///< The largest size that the file system allows (FAT: the cluster count of its type).
    u64 used_bytes{0};        ///< The bytes of the used clusters.
    u32 cluster_bytes{0};     ///< The bytes of a cluster.
};

/// The result of resize_volume().
struct ResizeReport {
    std::string file_system;  ///< The file system.
    u64 old_bytes{0};         ///< The bytes before.
    u64 new_bytes{0};         ///< The bytes after.
    u64 moved_bytes{0};       ///< The bytes of the clusters that moved.
    u64 clusters{0};          ///< The clusters after.
    u64 free_bytes{0};        ///< The free bytes after.
};

/// Tells if a volume at a byte offset of the drive is one that resize_volume() can change.
[[nodiscard]] bool can_resize_volume(RawDrive& drive, u64 offset);

/// Gives the sizes that resize_volume() allows for the volume of bytes at a byte offset. It reads the drive only.
/// It fails with unsupported for another file system (or an exFAT volume with two FATs, or a volume that is not clean),
/// with parse for a damaged volume and with the errors of the drive.
[[nodiscard]] Result<ResizeLimits> volume_resize_limits(RawDrive& drive, u64 offset, u64 bytes);

/// Changes the volume of old_bytes at a byte offset to new_bytes. Both sizes are multiples of the sector size, and
/// the drive must have new_bytes after the offset. The volume uses all of new_bytes that whole clusters fill. The
/// progress gives 0 to 1. It fails with invalid_argument for a size outside volume_resize_limits(), with the errors
/// of volume_resize_limits() and of the drive, and with conflict when cancel becomes true (the cancel is read only
/// between steps that leave the volume valid).
[[nodiscard]] Result<ResizeReport> resize_volume(RawDrive& drive, u64 offset, u64 old_bytes, u64 new_bytes,
                                                 const std::function<void(f64)>& progress = {},
                                                 const std::atomic<bool>* cancel = nullptr);

}  // namespace dc::fs
