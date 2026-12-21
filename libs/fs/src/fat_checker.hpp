// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The read-only checkers of the file systems with a file allocation table: check_fat() for FAT12, FAT16 and FAT32
/// (fat_check.cpp) and check_exfat() for exFAT (exfat_check.cpp). The base class FatTableChecker has the parts that
/// they share: the FAT in memory, the cluster chains, the sizes of the chains, the DOS dates and the comparison of the
/// used clusters with the allocation.
///
/// The steps follow the passes of fsck.fat (dosfstools) and fsck.exfat (exfatprogs): the boot sector and its backup,
/// the FAT, each folder from the root with each entry and its chain, then the clusters that no file uses.
///
/// In the repair mode (repair_volume()) the same walk also plans the changes: the base keeps the FAT changes in fat_
/// and writes the changed FAT sectors to each copy at the end (write_fat()), and it keeps the entry of each owner so
/// that a chain repair can change the first cluster and the size of the entry (set_entry(), which each subclass has
/// for its entry form) or delete the entry (drop_entry()).

#include "fat_layout.hpp"
#include "volume_checker.hpp"

#include <array>
#include <span>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace dc::fs::detail {

/// The base class of the FAT and exFAT checkers. A subclass sets the layout, calls load_fat(), walks the folders with
/// follow_chain() and check_chain_size(), and ends with check_clusters(). The ledger and the bitmap use cluster
/// numbers as the file system gives them: the first cluster of the data region is cluster 2.
class FatTableChecker : public VolumeChecker {
protected:
    /// Keeps the source, the options and the name of the file system.
    FatTableChecker(BlockSource& source, const CheckOptions& options, std::string file_system)
        : VolumeChecker(source, options, std::move(file_system)) {}

    /// Reads the first FAT (bits of 12, 16 or 32 per entry) into fat_, and compares the other copies with it. A copy
    /// that is not the same gives "fat-copies-differ". stride is the bytes from one copy to the next.
    [[nodiscard]] Result<void> load_fat(u64 offset, u64 bytes, u32 copies, u64 stride);

    /// Tells if a value is a cluster of the data region.
    [[nodiscard]] bool in_heap(u64 cluster) const noexcept { return cluster >= 2 && cluster < u64{clusters_} + 2; }
    /// Tells if a FAT value marks a bad cluster.
    [[nodiscard]] bool is_bad(u32 value) const noexcept { return value == bad_mark_; }
    /// Tells if a FAT value ends a chain.
    [[nodiscard]] bool is_end(u32 value) const noexcept { return value > bad_mark_; }
    /// Gives the byte offset of a cluster in the source.
    [[nodiscard]] u64 cluster_offset(u64 cluster) const noexcept {
        return heap_offset_ + (cluster >= 2 ? cluster - 2 : 0) * cluster_bytes_;
    }

    /// Keeps the path of a file or a folder and gives its owner number for the ledger.
    [[nodiscard]] u64 add_owner(std::string path);

    /// Follows the FAT chain from a first cluster and adds its runs to the ledger. It stops at the end mark, and gives
    /// "chain-invalid" (a link outside the volume or a reserved value), "chain-free" (a link to a free cluster),
    /// "chain-bad" (a link to a bad cluster) or "chain-loop" (the chain comes back to one of its clusters, found with
    /// the cycle search of Brent, which needs no memory for each cluster). It gives the count of clusters, and puts
    /// them in order in clusters when it is not null.
    u64 follow_chain(u32 first, u64 owner, u64 entry_offset, std::vector<u32>* clusters = nullptr);

    /// Adds the clusters of a run without a FAT chain (exFAT NoFatChain) to the ledger. A run outside the volume
    /// gives "entry-cluster-invalid" and false.
    bool add_run(u32 first, u64 count, u64 owner, u64 entry_offset);

    /// Compares the clusters of a chain with the size of its file: "chain-short" (a problem: the end of the file is
    /// missing) when the chain has less bytes than the size, "chain-long" (a warning: lost space) when the chain has
    /// more clusters than the size needs.
    void check_chain_size(u64 chain_clusters, u64 size, u64 owner, u64 entry_offset);

    /// Checks a DOS date and time (FAT and exFAT keep the same form) and gives "date-invalid" (info) for a month,
    /// a day, an hour, a minute or a second that is not possible. It only runs with the forensic option.
    void check_dos_time(u16 date, u16 time, u64 owner, const char* what, u64 entry_offset);

    /// Compares the ledger with an allocation bitmap indexed by cluster number (bits 0 and 1 set), and adds the
    /// findings of check_allocation(). Bad clusters and the reserved clusters 0 and 1 are not lost.
    void check_clusters(std::span<const u8> bitmap, std::vector<LedgerExtent> reserved);

    /// Gives UTF-8 text of UTF-16 units (a lone surrogate becomes U+FFFD).
    [[nodiscard]] static std::string name_text(std::u16string_view units);
    /// Gives the path of a name in a folder.
    [[nodiscard]] static std::string child_path(const std::string& folder, const std::string& name);

    /// Gives the path of an owner, for the text of a finding.
    [[nodiscard]] std::string describe(u64 owner) const;

    // ----- The repair mode -----

    /// The entry of an owner, for the repairs of its chain.
    struct OwnerRef {
        std::vector<u64> slots;  ///< The byte offsets of the 32-byte records of the entry; empty for none.
        u32 first{0};            ///< The first cluster.
        bool folder{false};      ///< The owner is a folder.
        bool contiguous{false};  ///< The clusters follow each other with no FAT chain (exFAT NoFatChain).
    };

    /// Keeps the entry of an owner (repair mode only).
    void set_ref(u64 owner, OwnerRef ref);
    /// Gives the entry of an owner, or nullptr for an owner without an entry (the root folder, $Bitmap).
    [[nodiscard]] const OwnerRef* ref_of(u64 owner) const noexcept;

    /// Sets a FAT entry in fat_ and marks its bytes to write to each copy.
    void fat_set(u32 cluster, u32 value);
    /// Marks all the bytes of the FAT to write to each copy (the copies are not the same).
    void fat_mark_all() { fat_all_ = true; }
    /// Gives the value that ends a chain.
    [[nodiscard]] u32 end_mark() const noexcept;
    /// Gives the clusters of a chain after the repairs of fat_, at most clusters_ (a loop stops there).
    [[nodiscard]] u64 chain_length(u32 first) const noexcept;
    /// Writes the changed sectors of fat_ to each FAT copy: copies of bytes at offset, stride bytes apart.
    Result<void> write_fat(u64 offset, u32 copies, u64 stride);

    /// Sets the first cluster and the size of the entry of an owner. A folder of FAT keeps the size 0.
    virtual void set_entry(u64 owner, u32 first, u64 size) = 0;
    /// Deletes the entry of an owner.
    virtual void drop_entry(u64 owner) = 0;

    /// Repairs a chain whose first cluster is not valid: a file loses its clusters, a folder its entry.
    void clear_start(u64 owner, std::string_view code);
    /// Keeps the ranges that two owners use, to cut the chain of one of them in cut_shared().
    void on_shared(u64 first_owner, u64 second_owner, u64 first, u64 count) override;
    /// Cuts the chain of each owner that uses a shared range before the first shared cluster in the order of its
    /// chain, as fsck.fat does. The owner that keeps the clusters is the one that is a folder, else the first.
    void cut_shared();

    /// The ranges that the repair mode found as shared: the owner to cut, the first cluster and the clusters.
    struct SharedRange {
        u64 owner{0};  ///< The owner whose chain the repair cuts.
        u64 first{0};  ///< The first shared cluster.
        u64 count{0};  ///< The shared clusters.
    };

    u32 clusters_{0};             ///< The clusters of the data region.
    u64 cluster_bytes_{0};        ///< The bytes of one cluster.
    u64 heap_offset_{0};          ///< The byte offset of cluster 2.
    u32 entry_bits_{32};          ///< The bits of one FAT entry: 12, 16 or 32.
    u32 bad_mark_{0x0FFFFFF7};    ///< The FAT value of a bad cluster; larger values end a chain.
    u64 size_limit_{0xFFFFFFFF};  ///< The largest file size of an entry.
    std::vector<u32> fat_;        ///< The entries of the first FAT, for clusters 0 to clusters_ + 1.
    ExtentLedger ledger_;         ///< The clusters of each file and folder.

private:
    /// Puts the value of an entry of fat_ in the bytes of one FAT sector (bytes from byte from of the FAT).
    void encode_sector(u64 from, std::span<u8> sector) const;

    std::vector<std::string> owners_;  ///< The path of each owner.
    std::vector<OwnerRef> refs_;       ///< The entry of each owner (repair mode only).
    std::vector<SharedRange> shared_;  ///< The shared ranges that cut_shared() repairs.
    std::vector<u8> fat_dirty_;        ///< A mark for each FAT sector of 512 bytes that fat_set() changed.
    u64 fat_need_{0};                  ///< The bytes of the FAT entries of the volume.
    bool fat_all_{false};              ///< All the FAT sectors are to write.
};

/// The checker of FAT12, FAT16 and FAT32.
class FatChecker final : public FatTableChecker {
public:
    /// Keeps the source and the options.
    FatChecker(BlockSource& source, const CheckOptions& options) : FatTableChecker(source, options, "FAT") {}

protected:
    /// Runs the passes: the boot sector, FSInfo and the backup boot sector, the FAT, the folders from the root, then
    /// the clusters.
    Result<void> check() override;

private:
    /// A folder that the walk must read.
    struct Folder {
        u32 cluster{0};    ///< The first cluster, 0 for the fixed root folder of FAT12 and FAT16.
        u32 parent{0};     ///< The first cluster of the parent folder, 0 for the root folder.
        u64 owner{0};      ///< The owner number of the folder.
        std::string path;  ///< The path, "/" for the root folder.
    };

    /// Checks the boot sector, its signature, the size of the volume and (FAT32) the backup boot sector and FSInfo.
    Result<void> check_boot(std::span<const u8> boot);
    /// Checks the media byte and the clean shutdown bits in the first two FAT entries.
    void check_fat_entries();
    /// Reads the records of a folder (from its chain, or the fixed root folder) and checks each one.
    Result<void> check_folder(const Folder& folder, std::vector<Folder>& todo);
    /// Makes the allocation bitmap from the FAT (bit c for cluster c) and the reserved runs of bad clusters, and finds
    /// the FAT values that are not possible.
    void scan_fat(std::vector<u8>& bitmap, std::vector<LedgerExtent>& reserved);
    /// Compares the free count and the next free cluster of FSInfo with the FAT.
    void check_fsinfo();
    /// Gives a short name of the form FSCKnnnnREN that the folder does not have, as fsck.fat does.
    [[nodiscard]] static std::array<char, 11> free_short_name(const std::unordered_set<std::string>& taken);

    /// Writes the first cluster and the size in the short record of the entry.
    void set_entry(u64 owner, u32 first, u64 size) override;
    /// Marks the long name records and the short record of the entry as deleted.
    void drop_entry(u64 owner) override;
    /// Marks records as deleted (E5h).
    void drop_records(std::span<const u64> slots);
    /// Frees the clusters that no file uses (fsck.fat without -f).
    void on_lost(u64 first, u64 count) override;

    FatBpb bpb_;                   ///< The BIOS parameter block.
    u64 fat_offset_{0};            ///< The byte offset of the first FAT.
    u64 root_offset_{0};           ///< The byte offset of the fixed root folder (FAT12 and FAT16).
    u64 fsinfo_offset_{0};         ///< The byte offset of FSInfo (FAT32), 0 for none.
    u32 fsinfo_free_{0xFFFFFFFF};  ///< The free count of FSInfo.
    u32 fsinfo_next_{0xFFFFFFFF};  ///< The next free cluster of FSInfo.
    u32 labels_{0};                ///< The volume label records in the root folder.
    u8 media_{0};                  ///< The media byte of the boot sector.
    std::vector<u8> visited_;      ///< One bit for each cluster that starts a folder that the walk read.
};

/// The checker of exFAT.
class ExfatChecker final : public FatTableChecker {
public:
    /// Keeps the source and the options.
    ExfatChecker(BlockSource& source, const CheckOptions& options) : FatTableChecker(source, options, "exFAT") {}

protected:
    /// Runs the passes: the boot region and its backup, the FAT, the root folder (allocation bitmap, up-case table,
    /// label), each entry set of each folder, then the clusters against the allocation bitmap.
    Result<void> check() override;

private:
    /// A folder that the walk must read.
    struct Folder {
        u32 cluster{0};          ///< The first cluster.
        bool contiguous{false};  ///< The clusters follow each other with no FAT chain.
        u64 size{0};             ///< The data length (0 for the root folder, which has a FAT chain).
        u64 owner{0};            ///< The owner number of the folder.
        std::string path;        ///< The path, "/" for the root folder.
    };

    /// Checks the main boot region (boot sector, extended boot sectors, checksum sector) and compares the backup.
    Result<void> check_boot_region();
    /// Reads the bytes of a folder from its chain or its run. It adds the clusters of the folder to the ledger.
    Result<std::vector<u8>> folder_bytes(const Folder& folder);
    /// Reads the allocation bitmap and the up-case table of the root folder entries.
    Result<void> load_root_tables(std::span<const u8> root);
    /// Checks each entry set of a folder.
    void check_folder(const Folder& folder, std::span<const u8> bytes, std::vector<Folder>& todo);
    /// Adds the clusters of a stream (a run or a chain) of an entry to the ledger and checks its size.
    void add_stream(u32 first, bool contiguous, u64 size, u64 owner, u64 entry_offset);
    /// Repairs the boot region: the main region from a valid backup, or its checksum, then the backup from the main.
    Result<void> repair_boot_region(std::vector<u8>& main, const std::vector<u8>* backup, bool main_ok);
    /// Writes the bytes of an entry set (records at slots) that differ from before.
    void write_set(std::span<const u64> slots, std::span<const u8> before, std::span<const u8> after);
    /// Reads the records of an entry set.
    [[nodiscard]] std::vector<u8> read_set(std::span<const u64> slots);
    /// Marks the records of an entry as not in use (bit 7 of the type clear).
    void drop_records(std::span<const u64> slots);
    /// Writes the first cluster, the data length and the valid data length of the stream of an entry, then its set
    /// checksum.
    void set_entry(u64 owner, u32 first, u64 size) override;
    /// Marks the records of the entry set as not in use.
    void drop_entry(u64 owner) override;
    /// Clears the bits of lost clusters in the copy of the allocation bitmap.
    void on_lost(u64 first, u64 count) override;
    /// Sets the bits of the clusters in use in the copy of the allocation bitmap.
    void on_free_in_use(u64 first, u64 count) override;
    /// Writes the bytes of the allocation bitmap that the repair changed.
    void write_bitmap();
    /// Compares the clusters of the files with the allocation bitmap, and the percent in use with the bitmap.
    void check_bitmap();
    /// Gives the byte offset in the source of a byte of a folder.
    [[nodiscard]] u64 folder_offset(const Folder& folder, usize at) const;

    ExfatBoot boot_;                    ///< The fields of the main boot sector.
    std::vector<u8> bitmap_;            ///< The allocation bitmap, bit i for cluster i + 2.
    std::vector<u8> bitmap_fixed_;      ///< The allocation bitmap with the repairs (repair mode only).
    std::vector<u32> bitmap_chain_;     ///< The clusters of the allocation bitmap.
    bool have_bitmap_{false};           ///< The root folder has a usable allocation bitmap.
    std::vector<u16> upcase_;           ///< The up-case table, expanded.
    std::vector<u32> folder_clusters_;  ///< The clusters of the folder that folder_bytes() read last.
    std::vector<u8> visited_;           ///< One bit for each cluster that starts a folder that the walk read.
    bool restored_{false};              ///< The repair wrote the backup boot region to the main boot region.
};

}  // namespace dc::fs::detail
