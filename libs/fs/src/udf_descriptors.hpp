// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Internal: the descriptors of a UDF volume (ECMA-167 3rd edition and the OSTA UDF
/// specification, revisions 1.02 to 2.60). IsoBuilder places the volume and calls these
/// functions to fill each block. Each function writes into zeroed memory.

#include <deckcast/base/types.hpp>
#include <deckcast/fs/iso9660.hpp>
#include <deckcast/fs/volume_header.hpp>

#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace dc::fs::udf {

/// The size of one logical block and one sector.
inline constexpr u32 kBlock = 2048;
/// The block of the first anchor volume descriptor pointer, from the session start.
inline constexpr u64 kAnchor = 256;
/// The first block of the main volume descriptor sequence, from the session start.
inline constexpr u64 kMainVds = 32;
/// The first block of the reserve volume descriptor sequence, from the session start.
inline constexpr u64 kReserveVds = 48;
/// The number of blocks of each volume descriptor sequence: the 16 that UDF asks for.
inline constexpr u64 kVdsBlocks = 16;
/// The block of the logical volume integrity descriptor, from the session start. A terminating
/// descriptor follows it.
inline constexpr u64 kIntegrity = 64;
/// The number of blocks of the integrity sequence.
inline constexpr u64 kIntegrityBlocks = 2;
/// The first block of the partition, from the session start: the block after the first anchor.
inline constexpr u64 kPartitionStart = kAnchor + 1;
/// The largest extent of a short allocation descriptor: 2^30 bytes less one block.
inline constexpr u64 kMaxExtent = 0x3FFFF800;
/// The number of short allocation descriptors that fit after a file entry in one block.
inline constexpr usize kMaxExtentsPerEntry = (kBlock - 176) / 8;
/// The number of long allocation descriptors that fit after a file entry in one block.
inline constexpr usize kMaxLongExtentsPerEntry = (kBlock - 176) / 16;
/// The allocation unit and the alignment unit of the metadata partition, in blocks.
inline constexpr u32 kMetadataUnit = 32;
/// The file type of the metadata file in the ICB tag.
inline constexpr u8 kTypeMetadata = 250;
/// The file type of the metadata mirror file in the ICB tag.
inline constexpr u8 kTypeMetadataMirror = 251;
/// The size of a file entry without its allocation descriptors.
inline constexpr usize kFileEntryBytes = 176;
/// The first unique ID of a file or a folder other than the root. UDF keeps 1 to 15 for other uses.
inline constexpr u64 kFirstUniqueId = 16;

/// The values of a volume that more than one descriptor holds.
struct Volume {
    u16 revision{0x0102};     ///< The UDF revision as BCD, for example 0x0201.
    VolumeHeader header;      ///< The identifiers and the dates.
    DateTime recorded;        ///< The recording date of the volume.
    u64 session_start{0};     ///< The first block of the session on the disc.
    u32 partition_length{0};  ///< The number of blocks of the partition.
    u32 root_entry{0};        ///< The block of the file entry of the root folder, in the partition.
    u64 next_unique_id{0};    ///< The next unique ID after the last file or folder.
    u32 files{0};             ///< The number of files.
    u32 folders{0};           ///< The number of folders, with the root.
    u32 metadata_file{0};     ///< UDF 2.50 and later: the block of the metadata file entry, in partition 0.
    u32 metadata_mirror{0};   ///< UDF 2.50 and later: the block of the metadata mirror file entry, in partition 0.
    /// Tells if the volume has a metadata partition: UDF 2.50 and later.
    [[nodiscard]] bool metadata() const noexcept { return revision >= 0x0250; }
    /// Gives the partition reference of the file set, the file entries and the folders: 1 (the metadata
    /// partition) from UDF 2.50, else 0.
    [[nodiscard]] u16 entry_partition() const noexcept { return metadata() ? 1 : 0; }
    /// Gives the descriptor version of the tags: 2 before UDF 2.00, 3 from UDF 2.00.
    [[nodiscard]] u16 descriptor_version() const noexcept { return revision >= 0x0200 ? 3 : 2; }
};

/// One short allocation descriptor: a run of blocks in the partition.
struct ShortExtent {
    u32 bytes{0};  ///< The length in bytes.
    u32 block{0};  ///< The first block, in the partition.
};

/// The kinds of allocation descriptors of a file entry.
enum class Descriptors : u8 {
    short_ad,  ///< Short allocation descriptors: the data is in the partition of the entry.
    long_ad,   ///< Long allocation descriptors in partition 0: file data next to a metadata partition.
};

/// The values of one file entry.
struct FileEntryInfo {
    u32 location{0};                                 ///< The block of the entry, in the partition.
    bool folder{false};                              ///< True for a folder.
    u8 type{0};                                      ///< The file type of the ICB tag. 0 gives 4 (folder) or 5 (file).
    Descriptors descriptors{Descriptors::short_ad};  ///< The kind of the allocation descriptors.
    u16 links{1};                                    ///< The number of file identifiers that point to the entry.
    u64 size{0};                                     ///< The information length in bytes.
    DateTime modified;                               ///< The access, modification and attribute date.
    u64 unique_id{0};                                ///< The unique ID: 0 for the root.
    std::vector<ShortExtent> extents;                ///< The data of the entry.
};

/// The values of one file identifier descriptor.
struct FileIdInfo {
    u32 location{0};           ///< The block that holds the start of the descriptor, in the partition.
    u8 characteristics{0};     ///< The bits: 1 hidden, 2 folder, 8 parent.
    std::span<const u8> name;  ///< The name as name_bytes gives it. Empty for the parent.
    u32 entry{0};              ///< The block of the file entry, in the partition.
    u64 unique_id{0};          ///< The unique ID of the entry.
};

/// The bit of a hidden entry in the file characteristics.
inline constexpr u8 kHiddenFid = 0x01;
/// The bit of a folder in the file characteristics.
inline constexpr u8 kFolderFid = 0x02;
/// The bit of the parent entry in the file characteristics.
inline constexpr u8 kParentFid = 0x08;

/// Reads the next code point of a UTF-8 text from byte i, and moves i past it. A bad sequence
/// gives U+FFFD and moves one byte.
[[nodiscard]] u32 next_code_point(std::string_view s, usize& i) noexcept;

/// Converts UTF-8 to UTF-16 code units. A bad sequence gives U+FFFD.
[[nodiscard]] std::u16string utf8_to_utf16(std::string_view s);

/// Gives the CRC of a descriptor: CRC-16 with the polynomial 0x1021 and start value 0.
[[nodiscard]] u16 crc16(std::span<const u8> bytes) noexcept;

/// Gives a name in OSTA compressed Unicode: the compression ID (8 or 16), then the characters.
/// The result is empty when the name has more than 254 bytes of characters in 8-bit form or 127
/// UTF-16 units.
[[nodiscard]] std::vector<u8> name_bytes(std::string_view name);

/// Gives the size of a file identifier descriptor with a name of n bytes, padded to 4 bytes.
[[nodiscard]] usize file_id_length(usize name_bytes) noexcept;

/// Writes the volume recognition sequence into 3 blocks: BEA01, NSR02 or NSR03, TEA01.
void write_recognition(std::span<u8> blocks, const Volume& v);

/// Writes an anchor volume descriptor pointer at a block of the session.
void write_anchor(std::span<u8> block, u64 at, const Volume& v);

/// Writes one volume descriptor sequence into 16 blocks from a block of the session: primary,
/// implementation use, partition, logical volume, unallocated space and terminating descriptors.
void write_sequence(std::span<u8> blocks, u64 at, const Volume& v);

/// Writes the logical volume integrity descriptor and a terminating descriptor into 2 blocks.
void write_integrity(std::span<u8> blocks, const Volume& v);

/// Writes the file set descriptor and a terminating descriptor into blocks 0 and 1 of the partition.
void write_file_set(std::span<u8> blocks, const Volume& v);

/// Writes a file entry into one block.
void write_file_entry(std::span<u8> block, const FileEntryInfo& e, const Volume& v);

/// Writes a file identifier descriptor at p and gives its length.
usize write_file_id(u8* p, const FileIdInfo& f, const Volume& v);

}  // namespace dc::fs::udf
