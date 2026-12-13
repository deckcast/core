// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// An NTFS 3.1 volume writer, from public documentation of the NTFS on-disk format (the boot sector, the MFT
/// file records with update sequence arrays, the attributes, the B+ tree indexes and the system files).
/// write_ntfs() puts a new volume with files and folders on a RawDrive, for example a USB drive with files of
/// 4 GiB or more that FAT32 cannot keep. Each file gets one run of clusters. The volume has no BIOS boot code
/// and an empty ($LogFile filled with FFh) journal, which the system starts when it mounts the volume.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/fat32.hpp>
#include <deckcast/fs/iso9660.hpp>
#include <deckcast/fs/removable_drive.hpp>

#include <atomic>
#include <functional>
#include <span>
#include <string>
#include <vector>

namespace dc::fs {

/// The options of a new NTFS volume.
struct NtfsOptions {
    std::string label;              ///< The volume label: up to 32 characters.
    u64 serial{0};                  ///< The volume serial number.
    u32 cluster_bytes{0};           ///< The cluster size: a power of two from the sector size to 4096. 0 selects 4096.
    u32 hidden_sectors{0};          ///< The sectors before the volume on the drive: the first sector of the partition.
    DateTime formatted;             ///< The date of the system files. A date that is not set gives 2000-01-01.
    std::span<const u8> boot_code;  ///< The BIOS boot code after the BPB (at most 426 bytes), or empty for code
                                    ///< that gives control back to the BIOS (INT 18h).
    bool small_files_in_records{true};  ///< Keeps a small file in its MFT record. When false, each file that is
                                        ///< not empty has clusters, so NtfsPlacement gives an offset for it.
};

/// The places of an NTFS volume.
struct NtfsLayout {
    u32 sector_size{512};    ///< The bytes of a sector.
    u64 sectors{0};          ///< The sectors of the volume, with the copy of the boot sector in the last one.
    u32 cluster_bytes{0};    ///< The bytes of a cluster.
    u64 clusters{0};         ///< The clusters of the volume (the sectors less the last one, in clusters).
    u32 record_bytes{1024};  ///< The bytes of an MFT file record.
    u64 mft_lcn{0};          ///< The first cluster of $MFT.
    u64 mft_records{0};      ///< The file records of $MFT.
    u64 mirror_lcn{0};       ///< The first cluster of $MFTMirr.
};

/// Where write_ntfs() put a file.
struct NtfsPlacement {
    std::string path;  ///< The path, as in FatNode.
    u64 record{0};     ///< The MFT file record of the file.
    u64 offset{0};     ///< The byte offset of the data from the start of the volume, or 0 for data in the record.
    u64 size{0};       ///< The size in bytes.
};

/// The result of write_ntfs().
struct NtfsReport {
    NtfsLayout layout;                 ///< The places of the volume.
    std::vector<NtfsPlacement> files;  ///< The place of each file, in the order of the nodes.
    u64 used_clusters{0};              ///< The clusters of the system files, the indexes and the files.
};

/// Writes a new NTFS volume of bytes at a byte offset of the drive, with the nodes (FatNode, of any size). The
/// offset and the bytes must be multiples of the sector size. It writes the boot sector and its copy, the system
/// files, the folder indexes and the files; the free clusters are not written. The progress gives 0 to 1. It fails
/// with invalid_argument for a bad path or name, a name that two nodes use (names compare without case), a
/// cluster size that is not allowed, or a volume that is too small (less than 8 MiB) or does not fit on the
/// drive, with the error of a FatReader, with the error of the drive, and with conflict when cancel becomes true.
[[nodiscard]] Result<NtfsReport> write_ntfs(RawDrive& drive, u64 offset, u64 bytes, const std::vector<FatNode>& nodes,
                                            const NtfsOptions& options = {},
                                            const std::function<void(f64)>& progress = {},
                                            const std::atomic<bool>* cancel = nullptr);

/// Gives the $UpCase table of the volume: the upper case UTF-16 code unit of each of the 65,536 code units, from
/// the simple upper case mappings of Unicode. Names compare with it, so that "a" and "A" are the same name.
[[nodiscard]] const std::vector<u16>& ntfs_upcase_table();

/// Gives the hash of a security descriptor that $Secure keeps: for each 32-bit little-endian word, the hash
/// rotated left by 3 bits plus the word.
[[nodiscard]] u32 ntfs_security_hash(std::span<const u8> descriptor) noexcept;

}  // namespace dc::fs
