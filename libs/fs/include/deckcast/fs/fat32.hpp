// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A FAT32 volume writer and an MBR partition table, from the Microsoft FAT specification (FAT32 File System
/// Specification, version 1.03) and the public MBR layout. write_fat32() puts a new volume with files and
/// folders on a RawDrive, for example a USB drive that boots with UEFI from \EFI\BOOT. Each file gets one run
/// of clusters, so a file is at one place on the drive. Long names use VFAT long name entries.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/iso9660.hpp>
#include <deckcast/fs/removable_drive.hpp>

#include <array>
#include <atomic>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace dc::fs {

/// Reads bytes of a file from a byte offset into out. It must fill all of out.
using FatReader = std::function<Result<void>(u64 offset, std::span<u8> out)>;

/// A file or a folder to put on a FAT32 volume.
struct FatNode {
    std::string path;    ///< The path with '/' between the names and no '/' at the start, for example "EFI/BOOT".
    bool folder{false};  ///< True for a folder. A folder of a file path that is not in the list is made.
    u64 size{0};         ///< The size of a file in bytes. It must be less than 4 GiB.
    DateTime modified;   ///< The date of the entry. A date that is not set or before 1980 gives 1980-01-01.
    FatReader read;      ///< Gives the data of a file. Not used for a folder or an empty file.
};

/// The options of a new FAT32 volume.
struct Fat32Options {
    std::string label{"NO NAME"};  ///< The volume label: up to 11 characters, put in upper case.
    u32 volume_id{0};              ///< The volume serial number.
    u32 cluster_bytes{0};          ///< The cluster size in bytes. 0 selects the size of the Microsoft table.
    u32 hidden_sectors{0};         ///< The sectors before the volume on the drive: the first sector of the partition.
    /// Puts BIOS boot code on the volume that starts \BOOTMGR, the Windows boot manager, with INT 13h LBA reads.
    /// The code is in the boot sector and in sector 2 (with copies at sectors 6 and 8). hidden_sectors must be
    /// correct. When false, the boot code calls INT 18h.
    bool bios_boot{false};
};

/// The places of a FAT32 volume, in sectors from its start.
struct Fat32Layout {
    u32 sector_size{512};        ///< The bytes of a sector.
    u64 sectors{0};              ///< The sectors of the volume.
    u32 sectors_per_cluster{0};  ///< The sectors of a cluster.
    u32 reserved_sectors{32};    ///< The sectors before the first FAT, with the boot sector and FSInfo.
    u32 fat_sectors{0};          ///< The sectors of one FAT. The volume has two.
    u32 clusters{0};             ///< The data clusters, numbered from 2.

    /// Gives the bytes of a cluster.
    [[nodiscard]] u64 cluster_bytes() const noexcept { return u64{sectors_per_cluster} * sector_size; }
    /// Gives the byte offset of the data area from the start of the volume.
    [[nodiscard]] u64 data_offset() const noexcept {
        return (u64{reserved_sectors} + 2 * u64{fat_sectors}) * sector_size;
    }
    /// Gives the byte offset of a cluster (2 or more) from the start of the volume.
    [[nodiscard]] u64 cluster_offset(u32 cluster) const noexcept {
        return data_offset() + u64{cluster - 2} * cluster_bytes();
    }
};

/// Plans a FAT32 volume of a number of bytes. The data area starts at a whole cluster. It fails with
/// invalid_argument for a sector size that is not 512, 1024, 2048 or 4096, a cluster size that is not a power of
/// two from the sector size to 64 KiB, and a size that gives fewer than 65,525 clusters (about 33 MB with the
/// smallest clusters) or more than FAT32 allows.
[[nodiscard]] Result<Fat32Layout> plan_fat32(u64 bytes, u32 sector_size, u32 cluster_bytes = 0);

/// Where write_fat32() put a file.
struct Fat32Placement {
    std::string path;      ///< The path, as in FatNode.
    u32 first_cluster{0};  ///< The first cluster, or 0 for an empty file.
    u64 offset{0};         ///< The byte offset of the data from the start of the volume.
    u64 size{0};           ///< The size in bytes.
};

/// The result of write_fat32().
struct Fat32Report {
    Fat32Layout layout;                 ///< The places of the volume.
    std::vector<Fat32Placement> files;  ///< The place of each file, in the order of the nodes.
    u32 used_clusters{0};               ///< The clusters of the folders and the files.
};

/// Writes a new FAT32 volume of bytes at a byte offset of the drive, with the nodes. The offset and the bytes must
/// be multiples of the sector size. It writes the boot sector, FSInfo and their copies, both FATs, the folders and
/// the files; the free clusters are not written. The progress gives 0 to 1. It fails with invalid_argument for a
/// bad path, a name that two nodes use, a file of 4 GiB or more, or a volume that is too small or does not fit on
/// the drive, with the error of a FatReader, with the error of the drive, and with conflict when cancel becomes true.
[[nodiscard]] Result<Fat32Report> write_fat32(RawDrive& drive, u64 offset, u64 bytes, const std::vector<FatNode>& nodes,
                                              const Fat32Options& options = {},
                                              const std::function<void(f64)>& progress = {},
                                              const std::atomic<bool>* cancel = nullptr);

/// Gives the 11 bytes of the short (8.3) name of a long name, with the number of the "~N" tail (0 for none).
/// A name that is a valid upper case 8.3 name gives itself with tail 0. Other names give the first 6 valid
/// characters, "~N" and the first 3 characters of the extension. Characters that a short name cannot have
/// become '_'.
[[nodiscard]] std::array<char, 11> fat_short_name(std::string_view name, u32 tail);

/// Tells if a name needs long name entries: it is not a valid upper case 8.3 name.
[[nodiscard]] bool fat_needs_long_name(std::string_view name);

/// Gives the checksum of a short name that each long name entry of it keeps.
[[nodiscard]] u8 fat_short_name_checksum(std::span<const char, 11> short_name) noexcept;

/// One entry of an MBR partition table.
struct MbrPartition {
    u8 type{0};          ///< The partition type, for example 0x0C (FAT32 with LBA) or 0x07 (NTFS or exFAT).
    bool active{false};  ///< The boot flag (0x80).
    u32 first{0};        ///< The first sector.
    u32 sectors{0};      ///< The number of sectors.
};

/// Makes the first sector of a drive: the boot code (up to 440 bytes), the disk signature, up to four partitions
/// and the 55h AAh signature. The CHS fields use 255 heads and 63 sectors for each track, or FEh FFh FFh after
/// the CHS limit. It fails with invalid_argument for more than four partitions or more than 440 bytes of code.
[[nodiscard]] Result<std::array<u8, 512>> make_mbr(std::span<const MbrPartition> partitions,
                                                   std::span<const u8> boot_code, u32 disk_signature);

/// Gives the boot code of an MBR or of a volume boot sector that does not boot with BIOS: it calls INT 18h, so
/// the BIOS tries the next boot device.
[[nodiscard]] std::span<const u8> no_bios_boot_code() noexcept;

/// Gives the BIOS boot code of an MBR that starts the active partition: it reads the first sector of the
/// partition to 0000:7C00 (LBA, or CHS when the BIOS has no LBA functions) and jumps to it with DL = the drive.
/// Use it with a volume that has Fat32Options::bios_boot.
[[nodiscard]] std::span<const u8> bios_mbr_code() noexcept;

/// Writes zeros over the partition tables of a drive: the first 64 KiB (the MBR and the GPT) and the last 64 KiB
/// (the copy of the GPT), so that no old table stays after a new MBR.
[[nodiscard]] Result<void> clear_partition_tables(RawDrive& drive);

}  // namespace dc::fs
