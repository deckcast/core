// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A UDF reader, from ECMA-167 (3rd edition) and the OSTA UDF specification (revisions 1.02 to 2.60): the anchor
/// volume descriptor pointer, the volume descriptor sequence, type 1 and metadata partition maps, the file set
/// descriptor, file entries and extended file entries with short, long and embedded allocation descriptors, and
/// file identifier descriptors. Windows installation ISOs keep their large files only in UDF; Dub reads them here.
/// The reader gives the same Entry values as the ISO 9660 reader.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/iso9660.hpp>

#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace dc::fs {

/// The facts of a UDF volume.
struct UdfInfo {
    std::string label;       ///< The logical volume identifier, for example "CCCOMA_X64FRE_EN-US_DV9".
    std::string volume_set;  ///< The volume set identifier of the primary volume descriptor.
    u16 revision{0};         ///< The UDF revision of the domain identifier, for example 0x0102 or 0x0250.
    u32 block_size{0};       ///< The logical block size, nearly always 2048.
    bool metadata{false};    ///< The volume has a metadata partition (UDF 2.50 and 2.60).
    DateTime recorded;       ///< The recording date of the primary volume descriptor.
};

/// An open UDF volume. The source must live longer than the volume. An entry gives its data in extents of source
/// blocks; an extent at kUnrecordedBlock reads as zeros, and a small file can keep its data in Entry::data.
class UdfVolume {
public:
    /// Gives the facts of the volume.
    [[nodiscard]] const UdfInfo& info() const noexcept { return info_; }

    /// Gives the root folder.
    [[nodiscard]] const Entry& root() const noexcept { return root_; }

    /// Lists a folder, without the parent entry and without deleted entries.
    [[nodiscard]] Result<std::vector<Entry>> list(const Entry& folder);

    /// Finds an entry from a path such as "/sources/install.wim". The names must match exactly.
    [[nodiscard]] Result<Entry> find(std::string_view path);

    /// Reads bytes of a file from a byte offset. The read stops at the end of the file; the result is the number of
    /// bytes read.
    [[nodiscard]] Result<usize> read(const Entry& file, u64 offset, std::span<u8> out);

    /// Visits all entries below the root, depth first, with the path of each entry such as "/sources/boot.wim".
    /// visit gives false to stop the walk. A folder that the walk saw already and a folder deeper than the limit are
    /// not opened.
    [[nodiscard]] Result<void> walk(const std::function<bool(const std::string& path, const Entry& entry)>& visit);

    /// One partition map: a physical partition, or the metadata partition on a physical partition.
    struct Map {
        bool metadata{false};                  ///< A metadata partition map.
        u64 start{0};                          ///< The first source block of the physical partition.
        u64 length{0};                         ///< The blocks of the physical partition.
        std::vector<Extent> metadata_extents;  ///< The extents of the metadata file, in source blocks.
    };

private:
    /// Lets open_udf fill the volume.
    friend Result<UdfVolume> open_udf(BlockSource& source, const ReadLimits& limits);

    /// Keeps the source and the limits.
    UdfVolume(BlockSource& source, ReadLimits limits) noexcept;

    /// Gives the source block of a logical block of a partition reference.
    [[nodiscard]] Result<u64> block_of(u16 partition, u64 lbn) const;
    /// Reads one logical block of a partition reference.
    [[nodiscard]] Result<std::vector<u8>> read_block(u16 partition, u64 lbn) const;
    /// Reads the file entry at an ICB and makes an Entry with the name.
    [[nodiscard]] Result<Entry> read_entry(u16 partition, u64 lbn, std::string name, bool folder) const;
    /// Reads the allocation descriptors of a file entry, with the extents that continue in other blocks.
    [[nodiscard]] Result<void> read_extents(std::span<const u8> ads, int type, u16 partition, u64 size, Entry& entry,
                                            int depth) const;

    BlockSource* source_;
    ReadLimits limits_;
    UdfInfo info_;
    std::vector<Map> maps_;
    Entry root_;
};

/// The block of an extent that has no data on the disc: it reads as zeros.
inline constexpr u64 kUnrecordedBlock = ~u64{0};

/// Opens the UDF volume of a source: the anchor at block 256 (or at the last block, or 256 blocks before it), the
/// main volume descriptor sequence (or the reserve sequence), the partitions, the file set and the root folder. The
/// source block size must be the logical block size of the volume. It fails with parse for a source without UDF and
/// with unsupported for sparable and virtual partitions (packet-written discs).
[[nodiscard]] Result<UdfVolume> open_udf(BlockSource& source, const ReadLimits& limits = {});

/// Tells if a source has a UDF volume recognition sequence ("NSR02" or "NSR03" in blocks 16 to 31 of 2048 bytes).
[[nodiscard]] bool has_udf(BlockSource& source);

/// Gives the UTF-8 text of an OSTA compressed Unicode string (CS0): a compression byte of 8 or 16, then the
/// characters. Other compression bytes give an empty text.
[[nodiscard]] std::string udf_cs0_to_utf8(std::span<const u8> bytes);

}  // namespace dc::fs
