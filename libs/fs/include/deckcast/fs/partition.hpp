// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Partition tables of hard disks, memory cards and disk images: the MBR with its extended partitions, the GUID
/// partition table (GPT) and the Apple partition map. read_partitions() finds the table of a source and gives each
/// partition as a byte range; partition_source() gives the blocks of one partition to a file system reader.
///
/// The layouts come from public specifications: the MBR and the extended boot records from the IBM PC partition
/// table convention, the GPT from the UEFI Specification (chapter 5, "GUID Partition Table (GPT) Disk Layout"),
/// and the Apple partition map from Apple's "Inside Macintosh: Devices" (the SCSI Manager chapter).

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/block_source.hpp>

#include <array>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace dc::fs {

/// The kind of partition table.
enum class PartitionScheme : u8 {
    none,   ///< The source has no partition table. It can be one volume ("superfloppy").
    mbr,    ///< A master boot record, with the logical partitions of its extended partitions.
    gpt,    ///< A GUID partition table.
    apple,  ///< An Apple partition map.
};

/// Gives the name of a scheme: "None", "MBR", "GPT" or "Apple partition map".
[[nodiscard]] const char* to_string(PartitionScheme scheme) noexcept;

/// One partition of a table.
struct Partition {
    u32 number{0};         ///< The number: MBR 1 to 4 for the primary entries and 5 and up for the logical ones;
                           ///< GPT the place in the entry array from 1; Apple the map entry from 1.
    u64 offset{0};         ///< The byte offset of the partition in the source.
    u64 bytes{0};          ///< The size in bytes.
    u8 mbr_type{0};        ///< MBR: the type byte, for example 07h (NTFS or exFAT) or 0Ch (FAT32 with LBA).
    bool bootable{false};  ///< MBR: the active flag (80h). GPT: the legacy BIOS bootable attribute.
    std::array<u8, 16> type_guid{};  ///< GPT: the partition type GUID, in the byte order of the disk.
    std::array<u8, 16> guid{};       ///< GPT: the unique partition GUID, in the byte order of the disk.
    u64 attributes{0};               ///< GPT: the attribute bits.
    std::string name;                ///< GPT and Apple: the name of the partition (UTF-8). Empty for MBR.
    std::string type;                ///< A short text of the type, for example "FAT32 (LBA)", "EFI system" or
                                     ///< "Apple_HFS".
};

/// The partition table of a source.
struct PartitionTable {
    PartitionScheme scheme{PartitionScheme::none};  ///< The kind of table.
    u32 sector_bytes{512};                          ///< The bytes of one sector of the table (512 or 4096 for GPT,
                                                    ///< the block size of the driver descriptor map for Apple).
    std::array<u8, 16> disk_guid{};                 ///< GPT: the disk GUID, in the byte order of the disk.
    u32 disk_signature{0};                          ///< MBR: the disk signature at byte 440.
    bool backup_gpt{false};                         ///< GPT: the primary table was bad, and the backup table was read.
    std::vector<Partition> partitions;              ///< The partitions, in the order of the table.
};

/// Reads the partition table of a source: a GPT (also behind a protective MBR, with the backup table when the
/// primary one is damaged), an Apple partition map, or an MBR with its extended partitions. Partitions that end
/// after the source are cut at its end; empty entries and partitions that start after the end are left out. A
/// source without a table gives the scheme none and no partition, for example a volume with a boot sector. It fails
/// only with the read errors of the source.
[[nodiscard]] Result<PartitionTable> read_partitions(BlockSource& source);

/// Gives the blocks of a partition as a source of 512-byte blocks. The parent must live longer than the source. The
/// last block is filled with zeros when the partition does not end on a 512-byte boundary.
[[nodiscard]] std::unique_ptr<BlockSource> partition_source(BlockSource& parent, const Partition& partition);

/// Gives a GUID in its text form, for example "C12A7328-F81F-11D2-BA4B-00A0C93EC93B". The first three fields are
/// little-endian on the disk.
[[nodiscard]] std::string guid_text(const std::array<u8, 16>& guid);

/// Reads a GUID in its text form, for example "C12A7328-F81F-11D2-BA4B-00A0C93EC93B", in the byte order of the disk
/// (the first three fields little-endian), as guid_text() writes it. Upper and lower case digits are valid. Other text
/// gives nothing.
[[nodiscard]] std::optional<std::array<u8, 16>> parse_guid(std::string_view text);

/// Gives the short text of an MBR type byte, for example "FAT32 (LBA)" for 0Ch, or "Type 9Ah" for an unknown type.
[[nodiscard]] std::string mbr_type_text(u8 type);

/// Gives the short text of a GPT partition type GUID, for example "EFI system", or the GUID text for an unknown type.
[[nodiscard]] std::string gpt_type_text(const std::array<u8, 16>& type_guid);

/// Tells if an MBR type byte is an extended partition (05h, 0Fh or 85h), which holds the logical partitions.
[[nodiscard]] bool is_extended_mbr_type(u8 type) noexcept;

/// Gives the CRC-32 (IEEE 802.3, reflected, as in the GPT header) of bytes.
[[nodiscard]] u32 gpt_crc32(std::span<const u8> bytes) noexcept;

}  // namespace dc::fs
