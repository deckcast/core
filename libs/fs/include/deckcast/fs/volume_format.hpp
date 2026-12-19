// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Formats a range of a drive with a new, empty file system: FAT32 (see fat32.hpp), NTFS (see ntfs.hpp) or exFAT.
/// format_volume() selects the writer of the kind. format_partition() formats one partition of a PartitionLayout and
/// gives the partition type that fits the file system.
///
/// The exFAT writer follows the exFAT file system specification that Microsoft published in 2019: the main and the
/// backup boot regions with their checksum, one FAT, the allocation bitmap, the up-case table (compressed, from the
/// simple upper case mappings of Unicode) and the root directory with the volume label.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/partition_layout.hpp>
#include <deckcast/fs/removable_drive.hpp>

#include <atomic>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace dc::fs {

/// The file systems that format_volume() writes.
enum class VolumeKind : u8 {
    fat32,  ///< FAT32: every system reads it; files are smaller than 4 GiB; the volume is 33 MB or more.
    exfat,  ///< exFAT: large files on USB drives and memory cards (the SDXC standard).
    ntfs,   ///< NTFS: Windows; large files, 8 MiB or more.
};

/// Gives the name of a kind: "FAT32", "exFAT" or "NTFS".
[[nodiscard]] const char* to_string(VolumeKind kind) noexcept;

/// Reads a kind from its name, in any case ("fat32", "exfat", "ntfs"). Other text fails with invalid_argument.
[[nodiscard]] Result<VolumeKind> parse_volume_kind(std::string_view name);

/// Gives the partition kind (see partition_kinds()) for a file system: "fat32" for FAT32, "ntfs" for exFAT and NTFS.
[[nodiscard]] const PartitionKind& partition_kind_of(VolumeKind kind) noexcept;

/// The options of format_volume().
struct FormatOptions {
    VolumeKind kind{VolumeKind::fat32};  ///< The file system.
    std::string label;                   ///< The volume label (FAT32: 11 characters, exFAT: 11, NTFS: 32).
    u32 cluster_bytes{0};                ///< The cluster size, or 0 for the default of the file system and size.
    u32 serial{0};                       ///< The volume serial number, or 0 for a number from the clock.
    u64 hidden_sectors{0};               ///< The sectors before the volume on the drive: the first sector of the
                                         ///< partition.
};

/// The facts of a new volume.
struct FormatReport {
    VolumeKind kind{VolumeKind::fat32};  ///< The file system.
    u64 offset{0};                       ///< The byte offset on the drive.
    u64 bytes{0};                        ///< The bytes of the volume.
    u32 cluster_bytes{0};                ///< The cluster size.
    u64 clusters{0};                     ///< The data clusters.
    u32 serial{0};                       ///< The volume serial number.
};

/// Writes a new, empty volume of bytes at a byte offset of the drive. The offset and the bytes must be multiples of
/// the sector size. It writes only the structures of the file system (the free space keeps its old bytes). The
/// progress gives 0 to 1. It fails with invalid_argument for a size that the file system does not allow or a cluster
/// size that it does not allow, with the error of the drive, and with conflict when cancel becomes true.
[[nodiscard]] Result<FormatReport> format_volume(RawDrive& drive, u64 offset, u64 bytes, const FormatOptions& options,
                                                 const std::function<void(f64)>& progress = {},
                                                 const std::atomic<bool>* cancel = nullptr);

/// Gives a layout entry with the partition type of a file system: the MBR type byte and the GPT type GUID of
/// partition_kind_of(), and no type of a label (type_code and type_id are cleared), so that the scheme of the layout
/// takes the label type that agrees with the MBR type byte (PartitionLayout::update()).
[[nodiscard]] LayoutEntry with_volume_type(LayoutEntry entry, VolumeKind kind);

/// Formats one partition of a layout: its range and its first sector (as hidden_sectors) come from the layout. It
/// gives the layout entry with the type of the file system (MBR type byte and GPT type GUID), for the caller to put
/// in the table with PartitionLayout::update() and write_partition_layout(). It fails with not_found for an unknown
/// partition and with the errors of format_volume().
[[nodiscard]] Result<LayoutEntry> format_partition(RawDrive& drive, const PartitionLayout& layout, u32 number,
                                                   FormatOptions options, const std::function<void(f64)>& progress = {},
                                                   const std::atomic<bool>* cancel = nullptr);

/// The places of an exFAT volume, in sectors from its start.
struct ExfatLayout {
    u32 sector_bytes{512};       ///< The bytes of a sector.
    u64 sectors{0};              ///< The sectors of the volume.
    u32 sectors_per_cluster{0};  ///< The sectors of a cluster.
    u32 fat_offset{0};           ///< The first sector of the FAT.
    u32 fat_sectors{0};          ///< The sectors of the FAT.
    u32 heap_offset{0};          ///< The first sector of the cluster heap (cluster 2).
    u32 clusters{0};             ///< The clusters of the heap.
};

/// Plans an exFAT volume: the default cluster size of Microsoft (4 KiB up to 256 MB, 32 KiB up to 32 GB, 128 KiB
/// above) or the cluster size of the options, the FAT after both boot regions, and the cluster heap at a whole
/// cluster. It fails with invalid_argument for a sector size that is not 512 to 4096, a cluster size that is not a
/// power of two from the sector size to 32 MiB, or a volume smaller than 1 MiB.
[[nodiscard]] Result<ExfatLayout> plan_exfat(u64 bytes, u32 sector_bytes, u32 cluster_bytes = 0);

/// Gives the checksum of the exFAT boot region: the first 11 sectors, without the VolumeFlags and PercentInUse
/// fields of the boot sector.
[[nodiscard]] u32 exfat_boot_checksum(std::span<const u8> eleven_sectors, u32 sector_bytes) noexcept;

/// Tells a volume that it now starts at another sector of the drive, after a copy or a move of its partition: the
/// hidden sectors of a FAT12, FAT16, FAT32 or NTFS boot sector (and of the FAT32 and NTFS backup boot sectors), or the
/// PartitionOffset of both exFAT boot regions with their checksums. The volume is at first_sector and has sectors
/// sectors. It gives true when it changed a volume, and false for another file system, a sector size that is not the
/// sector size of the drive, or a FAT or NTFS start past the 32-bit field. It fails with the errors of the drive.
[[nodiscard]] Result<bool> relocate_volume(RawDrive& drive, u64 first_sector, u64 sectors);

/// Gives the up-case table of exFAT in its compressed form (runs of identity mappings as FFFFh and the length), and
/// its checksum.
[[nodiscard]] const std::vector<u8>& exfat_upcase_table(u32* checksum = nullptr);

}  // namespace dc::fs
