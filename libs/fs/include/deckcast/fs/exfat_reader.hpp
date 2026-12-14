// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// An exFAT reader, from the Microsoft "exFAT File System Specification" (2019): the main boot sector, the FAT, the
/// cluster heap, and the directory entry sets (a File entry, a Stream Extension entry and File Name entries) with
/// their set checksum. Memory cards (SDXC), USB drives and camera media use it. The reader gives the same Entry
/// values as the ISO 9660 reader.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/iso9660.hpp>

#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace dc::fs {

/// The facts of an exFAT volume, from its boot sector and its root folder.
struct ExfatInfo {
    std::string label;      ///< The volume label of the root folder, or empty.
    u32 serial{0};          ///< The volume serial number.
    u32 sector_bytes{512};  ///< The bytes of one sector: 512 to 4096.
    u32 cluster_bytes{0};   ///< The bytes of one cluster.
    u32 clusters{0};        ///< The clusters of the cluster heap.
    u16 revision{0};        ///< The file system revision, for example 0x0100 (1.00).
};

/// An open exFAT volume. The source must live longer than the volume. Entry::id is the first cluster of the entry (0
/// for an empty file), and Entry::extents is empty: read() follows the FAT chain, or the clusters one after the
/// other for a file that has no FAT chain. Entry::modified has the offset from UTC when the volume keeps it.
class ExfatVolume {
public:
    /// Gives the facts of the volume.
    [[nodiscard]] const ExfatInfo& info() const noexcept { return info_; }
    /// Gives the root folder.
    [[nodiscard]] const Entry& root() const noexcept { return root_; }
    /// Lists a folder: the name of each File entry set whose checksum is valid. Entry sets with a bad checksum, the
    /// label, the allocation bitmap and the up-case table are left out. The hidden and the system flags set
    /// Entry::hidden.
    [[nodiscard]] Result<std::vector<Entry>> list(const Entry& folder);
    /// Finds an entry from a path such as "/DCIM/100CANON/IMG_0001.JPG". The names match without regard to the case
    /// of ASCII letters.
    [[nodiscard]] Result<Entry> find(std::string_view path);
    /// Reads bytes of a file from a byte offset. The read stops at the end of the file; the result is the number of
    /// bytes read. The bytes after the valid data length read as zeros. A chain that is shorter than the file gives
    /// parse.
    [[nodiscard]] Result<usize> read(const Entry& file, u64 offset, std::span<u8> out);
    /// Visits all entries below the root, depth first, with the path of each entry such as "/DCIM/100CANON". visit
    /// gives false to stop the walk. A folder that the walk saw already and a folder deeper than the limit are not
    /// opened.
    [[nodiscard]] Result<void> walk(const std::function<bool(const std::string& path, const Entry& entry)>& visit);

private:
    /// Lets open_exfat fill the volume.
    friend Result<ExfatVolume> open_exfat(BlockSource& source, const ReadLimits& limits);

    /// How the data of a file or a folder is kept, from its Stream Extension entry.
    struct Stream {
        bool contiguous{false};  ///< The clusters follow one another, without a FAT chain (the NoFatChain flag).
        u64 valid{0};            ///< The valid data length: the bytes after it read as zeros.
        u64 size{0};             ///< The data length.
    };

    /// Keeps the source and the limits.
    ExfatVolume(BlockSource& source, ReadLimits limits) noexcept;

    /// Gives the FAT entry of a cluster: the next cluster, or a value that ends the chain.
    [[nodiscard]] Result<u32> next_cluster(u32 cluster);
    /// Tells if a FAT value is not a next cluster in the volume.
    [[nodiscard]] bool chain_ends(u32 value) const noexcept;
    /// Gives the byte offset of a cluster in the source.
    [[nodiscard]] u64 cluster_offset(u32 cluster) const noexcept;
    /// Reads the bytes of a folder: the clusters of its chain, or of its contiguous run.
    [[nodiscard]] Result<std::vector<u8>> folder_bytes(const Entry& folder);

    BlockSource* source_;
    ReadLimits limits_;
    ExfatInfo info_;
    Entry root_;
    u64 fat_offset_{0};                                   ///< The byte offset of the first FAT.
    u64 heap_offset_{0};                                  ///< The byte offset of cluster 2.
    std::unordered_map<u64, std::vector<u8>> fat_cache_;  ///< FAT sectors that were read, by sector.
    std::unordered_map<u32, Stream> streams_;  ///< The streams of the entries that list() gave, by first cluster.
    u32 last_first_{0};                        ///< read(): the first cluster of the last file read.
    u64 last_index_{0};                        ///< read(): the index of the last cluster in its chain.
    u32 last_cluster_{0};                      ///< read(): the last cluster.
};

/// Opens the exFAT volume at the start of a source. It checks the main boot sector (the name "EXFAT", the zero
/// bytes, the shifts, the FAT and the cluster heap), and reads the root folder for the label. It fails with parse for
/// a source without exFAT.
[[nodiscard]] Result<ExfatVolume> open_exfat(BlockSource& source, const ReadLimits& limits = {});

/// Tells if the first sector of a source is an exFAT boot sector that open_exfat() accepts.
[[nodiscard]] bool has_exfat(BlockSource& source);

}  // namespace dc::fs
