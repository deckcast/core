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
#include <deckcast/fs/recover.hpp>
#include <deckcast/fs/volume.hpp>

#include <functional>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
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
class ExfatVolume final : public Volume {
public:
    /// Gives the facts of the volume.
    [[nodiscard]] const ExfatInfo& info() const noexcept { return info_; }
    /// Lists a folder: the name of each File entry set whose checksum is valid. Entry sets with a bad checksum, the
    /// label, the allocation bitmap and the up-case table are left out. The hidden and the system flags set
    /// Entry::hidden.
    [[nodiscard]] Result<std::vector<Entry>> list(const Entry& folder) override;
    /// Reads bytes of a file from a byte offset. The read stops at the end of the file; the result is the number of
    /// bytes read. The bytes after the valid data length read as zeros. A chain that is shorter than the file gives
    /// parse.
    [[nodiscard]] Result<usize> read(const Entry& file, u64 offset, std::span<u8> out) override;
    /// Finds the deleted files and folders (docs/specs/disc-storage.md, section 6.1). A delete clears the InUse bit
    /// of each entry of an entry set and the bits of its clusters in the allocation bitmap, so the name and the
    /// stream stay. The scan reads the deleted entry sets of each live folder, and each entry set of a deleted folder
    /// whose clusters are still free. A set counts when its checksum, with the InUse bits set again, is valid. The
    /// data of a file without a FAT chain is the clusters one after the other; the confidence is low when a live
    /// file uses some of them. The data of a file with a FAT chain is that chain when it is still complete and free;
    /// else the first cluster and the next free clusters, as for FAT. A volume without an allocation bitmap uses the
    /// FAT: a cluster is free when its FAT entry is 0. The scan drops a file whose first cluster is in use, a file
    /// without enough free clusters, and a file whose data is empty or one byte value only. It does not write to the
    /// source.
    [[nodiscard]] Result<std::vector<RecoveredFile>> deleted();
    /// Gives the byte ranges of the free clusters of the allocation bitmap (else of the FAT), joined where they follow
    /// each other, for find_lost_files(). Extent::block is a byte offset in the source.
    [[nodiscard]] Result<std::vector<Extent>> free_space() override;

protected:
    /// Compares a name in a path with the name of an entry: exFAT ignores the case of the letters.
    [[nodiscard]] bool names_match(std::string_view entry_name, std::string_view path_part) const override;
    /// Gives the depth limit of the read limits.
    [[nodiscard]] int max_depth() const noexcept override;
    /// Opens a folder that has a cluster. A folder entry with cluster 0 points back to the root.
    [[nodiscard]] bool can_open(const Entry& entry) const noexcept override;
    /// Gives the plan of a secure erase: the clusters of the entries and of all entries below them, then the writes
    /// that clear the InUse bit of their entry sets (with the names cleared), the bits of the clusters in the
    /// allocation bitmap, and the FAT entries of the clusters of FAT chains.
    [[nodiscard]] Result<ErasePlan> plan_erase(const std::vector<std::string>& paths) override;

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
    /// Gives the byte ranges in the source of the clusters that folder_bytes() reads.
    [[nodiscard]] Result<std::vector<Extent>> folder_places(const Entry& folder);
    /// An entry of a folder with the place of its entry set in the bytes of the folder.
    struct EntrySet {
        Entry entry;     ///< The entry, as list() gives it.
        usize at{0};     ///< The byte index of the File entry.
        usize count{0};  ///< The entries of the set, with the File entry.
    };
    /// Reads the entry sets of a folder in their order.
    [[nodiscard]] Result<std::vector<EntrySet>> sets(const Entry& folder);
    /// Gives the clusters of an entry that list() gave: its run without a FAT chain, else its chain.
    [[nodiscard]] Result<std::vector<u32>> entry_clusters(const Entry& entry);
    /// Adds the entry set of one path to the patches of a plan, and its clusters (with those below it) to clusters;
    /// the clusters of FAT chains also go to chained.
    [[nodiscard]] Result<void> add_to_plan(const std::string& path, ErasePlan& plan, std::vector<u32>& clusters,
                                           std::vector<u32>& chained);
    /// Reads the type byte of the entry at a byte offset of the source.
    [[nodiscard]] Result<u8> read_entry_type(u64 offset);
    /// Gives the writes that clear the bits of the clusters in the allocation bitmap.
    [[nodiscard]] Result<std::vector<BytePatch>> bitmap_patches(const std::vector<u32>& clusters);
    /// Gives the writes that set the FAT entries of the clusters to 0.
    [[nodiscard]] Result<std::vector<BytePatch>> fat_patches(std::vector<u32> clusters);
    /// A folder that deleted() reads.
    struct ScanFolder {
        std::vector<u8> bytes;  ///< The entries.
        std::string path;       ///< The path, or empty text for the root folder.
        bool gone{false};       ///< True for a deleted folder: each entry set in it is deleted too.
        int depth{0};           ///< The depth below the root folder.
        Entry entry;            ///< A live folder: its entry, for list().
    };
    /// Reads the allocation bitmap of the root folder for deleted(), once.
    [[nodiscard]] Result<void> load_bitmap();
    /// Tells if a cluster is in use: its bit in the allocation bitmap, or a FAT entry that is not 0 without a bitmap.
    [[nodiscard]] Result<bool> cluster_used(u32 cluster);
    /// Gives the byte ranges of the deleted data that starts at a cluster, and the confidence, or nullopt when the
    /// first cluster is in use or the free clusters are too few.
    [[nodiscard]] Result<std::optional<std::pair<std::vector<Extent>, Confidence>>> deleted_ranges(u32 first, u64 size,
                                                                                                   bool contiguous);
    /// Reads the entry sets of a folder for deleted(): gives the deleted items and queues the deleted folders.
    [[nodiscard]] Result<void> scan_folder(const ScanFolder& folder, std::vector<ScanFolder>& todo, std::set<u32>& seen,
                                           std::vector<RecoveredFile>& out);

    BlockSource* source_;
    ReadLimits limits_;
    ExfatInfo info_;
    u64 fat_offset_{0};                                   ///< The byte offset of the first FAT.
    u64 heap_offset_{0};                                  ///< The byte offset of cluster 2.
    std::unordered_map<u64, std::vector<u8>> fat_cache_;  ///< FAT sectors that were read, by sector.
    std::unordered_map<u32, Stream> streams_;  ///< The streams of the entries that list() gave, by first cluster.
    u32 last_first_{0};                        ///< read(): the first cluster of the last file read.
    u64 last_index_{0};                        ///< read(): the index of the last cluster in its chain.
    u32 last_cluster_{0};                      ///< read(): the last cluster.
    std::vector<u8> bitmap_;                   ///< deleted(): the allocation bitmap, a bit for each cluster from 2.
    std::vector<Extent> bitmap_places_;        ///< The byte ranges of the source that bitmap_ came from.
    bool bitmap_loaded_{false};                ///< deleted(): load_bitmap() ran.
};

/// Opens the exFAT volume at the start of a source. It checks the main boot sector (the name "EXFAT", the zero
/// bytes, the shifts, the FAT and the cluster heap), and reads the root folder for the label. It fails with parse for
/// a source without exFAT.
[[nodiscard]] Result<ExfatVolume> open_exfat(BlockSource& source, const ReadLimits& limits = {});

/// Tells if the first sector of a source is an exFAT boot sector that open_exfat() accepts.
[[nodiscard]] bool has_exfat(BlockSource& source);

}  // namespace dc::fs
