// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A FAT12, FAT16 and FAT32 reader, from the Microsoft "FAT32 File System Specification" (version 1.03): the BIOS
/// parameter block, the FAT type from the count of clusters, the cluster chains of the file allocation table, the
/// fixed root folder of FAT12 and FAT16, the root cluster of FAT32, short names (8.3, with the lowercase flags of
/// Windows NT) and long names. Memory cards, USB drives, floppies and the EFI system partitions of hard disks use
/// it. The reader gives the same Entry values as the ISO 9660 reader.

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
#include <vector>

namespace dc::fs {

/// The kind of FAT, from the count of clusters.
enum class FatType : u8 {
    fat12,  ///< Fewer than 4085 clusters.
    fat16,  ///< Fewer than 65525 clusters.
    fat32,  ///< 65525 clusters or more.
};

/// Gives "FAT12", "FAT16" or "FAT32".
[[nodiscard]] const char* to_string(FatType type) noexcept;

/// The facts of a FAT volume, from its boot sector.
struct FatInfo {
    FatType type{FatType::fat12};  ///< The kind of FAT.
    std::string label;             ///< The volume label of the root folder, else of the boot sector, else empty.
    std::string oem;               ///< The OEM name of the boot sector, for example "MSWIN4.1" or "mkfs.fat".
    u32 serial{0};                 ///< The volume serial number.
    u32 sector_bytes{512};         ///< The bytes of one sector: 512, 1024, 2048 or 4096.
    u32 cluster_bytes{0};          ///< The bytes of one cluster.
    u32 clusters{0};               ///< The count of clusters of the data region.
    u64 sectors{0};                ///< The sectors of the volume.
    u32 fats{0};                   ///< The copies of the FAT.
    u32 reserved_sectors{0};       ///< The sectors before the first FAT: the boot sector and the other reserved sectors.
    u32 fat_sectors{0};            ///< The sectors of one copy of the FAT.
    u32 root_sectors{0};           ///< The sectors of the fixed root folder after the FATs (0 for FAT32).
};

/// An open FAT volume. The source must live longer than the volume. For FAT, Entry::id is the first cluster of the
/// entry (0 for an empty file and for the fixed root folder), and Entry::extents is empty: read() follows the
/// cluster chain. Dates are local time; FAT keeps no offset from UTC.
class FatVolume final : public Volume {
public:
    /// Gives the facts of the volume.
    [[nodiscard]] const FatInfo& info() const noexcept { return info_; }
    /// Lists a folder: the long name of each entry (else the short name), without ".", "..", the volume label and
    /// deleted entries.
    [[nodiscard]] Result<std::vector<Entry>> list(const Entry& folder) override;
    /// Reads bytes of a file from a byte offset. The read stops at the end of the file; the result is the number of
    /// bytes read. A chain that is shorter than the file gives parse.
    [[nodiscard]] Result<usize> read(const Entry& file, u64 offset, std::span<u8> out) override;
    /// Gives the byte ranges of the data of a file or a folder in the source, from its cluster chain. A file with no
    /// cluster gives no range. Here Extent::block is a byte offset in the source.
    [[nodiscard]] Result<std::vector<Extent>> extents(const Entry& entry);
    /// Finds the deleted files and folders (docs/specs/disc-storage.md, section 6.1). It reads the deleted records of
    /// each live folder, and of each deleted folder whose first cluster is still free. A long name comes back from
    /// its long name records; the checksum of the short name then gives the first letter, which the delete wrote
    /// over. Without them, "_" stands for the first letter. The data of a file is its first cluster, then the next
    /// free clusters until the size is complete. A deleted folder gives the records of its first cluster. While they
    /// have no end mark, the next free cluster (in the next 4096 clusters) that looks like records and does not start
    /// another folder gives more records. The
    /// scan drops a file whose first cluster is in use, a file without enough free clusters, and a file whose data
    /// is empty or one byte value only. It does not write to the source.
    [[nodiscard]] Result<std::vector<RecoveredFile>> deleted();
    /// Gives the byte ranges of the free clusters (FAT entry 0), joined where they follow each other, for
    /// find_lost_files(). Extent::block is a byte offset in the source.
    [[nodiscard]] Result<std::vector<Extent>> free_space() override;

protected:
    /// Compares a name in a path with the name of an entry: FAT ignores the case of the letters.
    [[nodiscard]] bool names_match(std::string_view entry_name, std::string_view path_part) const override;
    /// Gives the depth limit of the read limits.
    [[nodiscard]] int max_depth() const noexcept override;
    /// Opens a folder that has a cluster. A folder entry with cluster 0 points back to the root.
    [[nodiscard]] bool can_open(const Entry& entry) const noexcept override;
    /// Gives the plan of a secure erase: the clusters of the entries and of all entries below them, then the writes
    /// that mark their records deleted (with the names cleared) and free the clusters in each FAT. FAT32 also gets the
    /// free count of FSInfo marked as not known.
    [[nodiscard]] Result<ErasePlan> plan_erase(const std::vector<std::string>& paths) override;

private:
    /// An entry of a folder with the places of its records in the bytes of the folder.
    struct Record {
        Entry entry;     ///< The entry, as list() gives it.
        usize first{0};  ///< The byte index of the first record: the first long name record, else the short record.
        usize last{0};   ///< The byte index of the short record.
    };
    /// Reads the records of a folder in their order, without ".", "..", the label and deleted records.
    [[nodiscard]] Result<std::vector<Record>> records(const Entry& folder);
    /// Gives the clusters of a chain in order. A first cluster outside the volume gives no cluster.
    [[nodiscard]] Result<std::vector<u32>> chain(u32 first);
    /// Gives the byte ranges in the source where the records of a folder are.
    [[nodiscard]] Result<std::vector<Extent>> record_places(const Entry& folder);
    /// Adds the records of one path to the patches of a plan, and its clusters (with those below it) to clusters.
    [[nodiscard]] Result<void> add_to_plan(const std::string& path, ErasePlan& plan, std::vector<u32>& clusters);
    /// Gives the writes that set the FAT entries of the clusters to 0 in each FAT.
    [[nodiscard]] Result<std::vector<BytePatch>> free_patches(std::vector<u32> clusters);
    /// A folder that deleted() reads.
    struct ScanFolder {
        std::vector<u8> bytes;  ///< The records.
        std::string path;       ///< The path, or empty text for the root folder.
        bool gone{false};       ///< True for a deleted folder: each record in it is deleted too.
        int depth{0};           ///< The depth below the root folder.
        Entry entry;            ///< A live folder: its entry, for list().
    };

    /// Reads the records of a folder for deleted(): gives the deleted items and queues the folders to read next.
    [[nodiscard]] Result<void> scan_folder(const ScanFolder& folder, std::vector<ScanFolder>& todo, std::set<u32>& seen,
                                           std::vector<RecoveredFile>& out);
    /// Gives the item of a deleted file record, or nullopt when its data is not there any more.
    [[nodiscard]] Result<std::optional<RecoveredFile>> recover_file(RecoveredFile item, u32 first);
    /// Tells if the FAT entry of a cluster is 0 (free).
    [[nodiscard]] Result<bool> cluster_free(u32 cluster);

    /// Lets open_fat fill the volume.
    friend Result<FatVolume> open_fat(BlockSource& source, const ReadLimits& limits);

    /// Keeps the source and the limits.
    FatVolume(BlockSource& source, ReadLimits limits) noexcept;

    /// Gives the FAT entry of a cluster: the next cluster, or a value of the end-of-chain range.
    [[nodiscard]] Result<u32> next_cluster(u32 cluster);
    /// Tells if a FAT entry ends a chain (end of chain, bad cluster, free, or out of the volume).
    [[nodiscard]] bool chain_ends(u32 value) const noexcept;
    /// Gives the byte offset of a cluster in the source.
    [[nodiscard]] u64 cluster_offset(u32 cluster) const noexcept;
    /// Reads the records of a folder: the fixed root region, or the clusters of its chain.
    [[nodiscard]] Result<std::vector<u8>> folder_bytes(const Entry& folder);

    BlockSource* source_;
    ReadLimits limits_;
    FatInfo info_;
    u64 fat_offset_{0};     ///< The byte offset of the first FAT.
    u64 fat_bytes_{0};      ///< The bytes of one FAT.
    u64 fsinfo_offset_{0};  ///< FAT32: the byte offset of the FSInfo sector, or 0 without a valid one.
    u64 root_offset_{0};    ///< FAT12 and FAT16: the byte offset of the fixed root folder.
    u32 root_entries_{0};   ///< FAT12 and FAT16: the records of the fixed root folder.
    u64 data_offset_{0};    ///< The byte offset of cluster 2.
    std::unordered_map<u64, std::vector<u8>> fat_cache_;  ///< FAT sectors that were read, by sector.
    u32 last_first_{0};                                   ///< read(): the first cluster of the last file read.
    u64 last_index_{0};                                   ///< read(): the index of the last cluster in its chain.
    u32 last_cluster_{0};                                 ///< read(): the last cluster.
};

/// Opens the FAT12, FAT16 or FAT32 volume at the start of a source. It checks the boot sector (the jump, the bytes
/// of a sector, the sectors of a cluster, the reserved sectors and the FATs), finds the FAT type from the count of
/// clusters, and reads the root folder for the label. It fails with parse for a source without FAT and with
/// unsupported for an exFAT volume.
[[nodiscard]] Result<FatVolume> open_fat(BlockSource& source, const ReadLimits& limits = {});

/// Tells if the first sector of a source is a FAT boot sector that open_fat() accepts.
[[nodiscard]] bool has_fat(BlockSource& source);

}  // namespace dc::fs
