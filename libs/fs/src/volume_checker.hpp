// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The base class of the read-only consistency checkers (volume_check.hpp), and the extent ledger that the checkers
/// share: the findings with a limit for each code, the progress and the cancel, the byte reads, and the comparison of
/// the clusters that the files use with the allocation bitmap of the volume.
///
/// The base also has the repair mode of repair_volume(). A checker in the repair mode reads the volume as in a check,
/// and for each finding that it can fix it calls fix() (the action for the report) and patch() (the bytes to write).
/// The patches go to a cache of whole sectors; the reads of the checker see them, so that two changes of one
/// structure in a pass build on each other. apply() writes the changed sectors to the drive after the pass.

#include <deckcast/fs/volume_check.hpp>

#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace dc::fs::detail {

/// One range of clusters that one owner uses.
struct LedgerExtent {
    u64 first{0};  ///< The first cluster.
    u64 count{0};  ///< The clusters.
    u64 owner{0};  ///< The owner: an MFT record, an inode, a catalog node ID or a first cluster.
};

/// The clusters that the files of a volume use, from the metadata. The checker adds an extent for each run, then
/// calls finish(): the ledger sorts the extents once (n log n) and then finds the overlaps and the used ranges in one
/// pass, without a bit for each cluster of the volume.
class ExtentLedger {
public:
    /// Adds a range of clusters of an owner. A range of 0 clusters is not kept.
    void add(u64 first, u64 count, u64 owner);
    /// Sorts the extents. Call it after the last add() and before overlaps() and used().
    void finish();
    /// Calls the function for each range that two owners use: the owner of the earlier extent, the other owner, the
    /// first cluster and the clusters. Each extent is compared with the extent before it that ends last, so that each
    /// shared cluster gives a call at least once.
    void overlaps(const std::function<void(u64, u64, u64, u64)>& found) const;
    /// Gives the used ranges, sorted and joined where they touch or overlap.
    [[nodiscard]] const std::vector<LedgerExtent>& used() const noexcept { return used_; }
    /// Gives the clusters of the used ranges.
    [[nodiscard]] u64 used_clusters() const noexcept { return used_clusters_; }
    /// Gives the number of extents.
    [[nodiscard]] usize size() const noexcept { return extents_.size(); }

private:
    std::vector<LedgerExtent> extents_;
    std::vector<LedgerExtent> used_;
    u64 used_clusters_{0};
};

/// Calls the function for each run of bits of a value (true: set bits) in [from, to) of a bitmap (bit i is bit i % 8
/// of byte i / 8): the first bit and the bits. It skips whole 64-bit words that have no bit of the value.
void for_each_bit_run(std::span<const u8> bitmap, u64 from, u64 to, bool value,
                      const std::function<void(u64, u64)>& run);

/// Finds the first run of count clusters in [from, to) that a bitmap gives as free and that no used range has. The
/// used ranges are sorted and do not overlap, as ExtentLedger::used() gives them. The result is empty when no run is
/// long enough.
[[nodiscard]] std::optional<u64> find_free_run(std::span<const u8> bitmap, const std::vector<LedgerExtent>& used,
                                               u64 from, u64 to, u64 count);

/// Counts the set bits in [0, bits) of a bitmap.
[[nodiscard]] u64 count_set_bits(std::span<const u8> bitmap, u64 bits) noexcept;

/// The base class of a checker. A subclass reads the structures of its file system in check() and calls add() for
/// each finding. run() calls check() and then makes the report: the findings in the order of their level, and the
/// count of each code.
class VolumeChecker {
public:
    /// Lets subclasses clean up.
    virtual ~VolumeChecker() = default;
    VolumeChecker(const VolumeChecker&) = delete;
    VolumeChecker& operator=(const VolumeChecker&) = delete;

    /// Runs the check and gives the report. It fails only with the error that check() gives.
    [[nodiscard]] Result<ConsistencyReport> run();

    /// Turns on the repair mode before run(): the checker plans the changes of the findings that it can fix.
    void enable_repair() noexcept { repair_ = true; }
    /// Gives the changes that the last run() planned.
    [[nodiscard]] std::vector<RepairAction> take_actions() { return std::move(actions_); }
    /// Writes the changed sectors to the drive of the volume, which starts at a byte offset of the drive, and gives
    /// the count of sectors. The sectors that follow each other go in one write.
    [[nodiscard]] Result<u64> apply(RawDrive& drive, u64 volume_offset);

protected:
    /// Keeps the source, the options and the name of the file system.
    VolumeChecker(BlockSource& source, const CheckOptions& options, std::string file_system);

    /// Reads the structures of the volume and adds the findings. An error stops the check.
    [[nodiscard]] virtual Result<void> check() = 0;

    /// Adds a finding. After options().max_findings_per_code findings of a code, it only counts them.
    void add(FindingLevel level, std::string_view code, std::string text, u64 offset = 0);
    /// Tells if the cancel flag is set, and marks the report as cancelled.
    [[nodiscard]] bool stopped();
    /// Gives the progress, 0 to 1, to the progress function of the options.
    void progress(f64 value) const;
    /// Reads bytes at a byte offset of the source. It fails for bytes past the end of the source.
    [[nodiscard]] Result<void> read(u64 offset, std::span<u8> out);
    /// Gives the bytes of the source.
    [[nodiscard]] u64 source_bytes() const noexcept;

    /// Compares the used ranges of a ledger with an allocation bitmap of clusters bits. It adds a "cross-link"
    /// problem for each range that two owners use, a "bitmap-free-in-use" problem for each range that a file uses and
    /// the bitmap gives as free, and a "bitmap-lost" warning for each range that the bitmap gives as used and no file
    /// uses. reserved gives the clusters that the file system uses without an owner in the ledger (they are not lost).
    /// describe gives the text of an owner, cluster_offset the byte offset of a cluster. It sets the cluster counts of
    /// the statistics.
    void check_allocation(ExtentLedger& ledger, std::span<const u8> bitmap, u64 clusters,
                          const std::vector<LedgerExtent>& reserved, const std::function<std::string(u64)>& describe,
                          const std::function<u64(u64)>& cluster_offset);

    /// Tells if the checker is in the repair mode, and did not pause it.
    [[nodiscard]] bool repairing() const noexcept { return repair_ && !paused_; }
    /// Stops the plan of changes for the rest of the pass: the checker only adds findings. A checker calls it after a
    /// change that makes the facts that it read before not correct any more; the next pass reads them again.
    void pause_repair() noexcept { paused_ = true; }
    /// Continues the plan of changes.
    void resume_repair() noexcept { paused_ = false; }
    /// Tells if the repair mode planned a change in this pass.
    [[nodiscard]] bool has_actions() const noexcept { return !actions_.empty(); }
    /// Adds a change to the actions of the repair.
    void fix(std::string_view code, std::string text, u64 offset);
    /// Puts bytes at a byte offset of the volume in the cache of changed sectors. It fails for bytes past the end of
    /// the source, or a sector that cannot be read.
    Result<void> patch(u64 offset, std::span<const u8> bytes);
    /// Plans a copy of bytes of the volume to another place, in whole sectors. apply() makes the copies before it
    /// writes the changed sectors, so that the memory does not hold the data. The reads of this pass do not see the
    /// copy.
    void copy_later(u64 from, u64 to, u64 bytes) { copies_.push_back({from, to, bytes, std::nullopt}); }
    /// Plans to fill bytes of the volume with a value, in whole sectors, as copy_later() plans a copy.
    void fill_later(u64 to, u64 bytes, u8 value) { copies_.push_back({0, to, bytes, value}); }

    /// In the repair mode, check_allocation() calls this for a range of clusters that two owners use (an owner of
    /// ~0 is a reserved range). The base does nothing.
    virtual void on_shared(u64 first_owner, u64 second_owner, u64 first, u64 count);
    /// In the repair mode, check_allocation() calls this for a range that the bitmap gives as used and no file uses.
    /// The base does nothing.
    virtual void on_lost(u64 first, u64 count);
    /// In the repair mode, check_allocation() calls this for a range that a file uses and the bitmap gives as free.
    /// The base does nothing.
    virtual void on_free_in_use(u64 first, u64 count);

    /// Makes check_allocation() report a range that one owner uses two times as a "cross-link". A FAT chain with a
    /// loop does that and has its own finding, so the base does not report it.
    void report_own_overlaps() noexcept { own_overlaps_ = true; }

    /// Gives the options.
    [[nodiscard]] const CheckOptions& options() const noexcept { return options_; }
    /// Gives the source. In the repair mode, its reads see the changed sectors.
    [[nodiscard]] BlockSource& source() noexcept { return repair_ ? static_cast<BlockSource&>(view_) : source_; }

    ConsistencyReport report_;  ///< The report that run() gives. A subclass sets the facts and the statistics.

private:
    /// The source with the changed sectors of the repair mode over it.
    class PatchedView final : public BlockSource {
    public:
        /// Keeps the checker.
        explicit PatchedView(VolumeChecker& checker) noexcept : checker_(checker) {}
        /// Gives the block size of the source.
        [[nodiscard]] u32 block_size() const noexcept override { return checker_.source_.block_size(); }
        /// Gives the blocks of the source.
        [[nodiscard]] u64 block_count() const noexcept override { return checker_.source_.block_count(); }
        /// Reads the source, then copies the changed sectors over the bytes.
        Result<void> read(u64 first, u32 count, std::span<u8> out) override;

    private:
        VolumeChecker& checker_;
    };

    /// One copy of copy_later() or fill_later().
    struct PlannedCopy {
        u64 from{0};             ///< The byte offset of the data.
        u64 to{0};               ///< The byte offset of the new place.
        u64 bytes{0};            ///< The bytes.
        std::optional<u8> fill;  ///< The value to write in place of the data at from.
    };

    /// Copies the changed sectors of the cache over the bytes of a read at a byte offset.
    void overlay(u64 offset, std::span<u8> out) const;

    BlockSource& source_;
    const CheckOptions& options_;
    std::unordered_map<std::string, usize> code_index_;  ///< The place of each code in report_.counts.
    PatchedView view_{*this};                            ///< What source() gives in the repair mode.
    bool repair_{false};                                 ///< The repair mode is on.
    bool paused_{false};                                 ///< pause_repair() stopped the plan of changes.
    std::vector<PlannedCopy> copies_;                    ///< The copies of the repair mode.
    bool own_overlaps_{false};                           ///< A range that one owner uses two times is damage.
    std::vector<RepairAction> actions_;                  ///< The changes of the repair mode.
    std::map<u64, std::vector<u8>> patched_;             ///< The changed sectors, by sector index.
};

/// Makes a checker of a file system in a source, for repair_volume().
using RepairerFactory = std::unique_ptr<VolumeChecker> (*)(BlockSource& source, const CheckOptions& options);

/// Makes the FAT12, FAT16 and FAT32 checker (fat_check.cpp).
[[nodiscard]] std::unique_ptr<VolumeChecker> make_fat_checker(BlockSource& source, const CheckOptions& options);
/// Makes the exFAT checker (exfat_check.cpp).
[[nodiscard]] std::unique_ptr<VolumeChecker> make_exfat_checker(BlockSource& source, const CheckOptions& options);
/// Makes the ext2, ext3 and ext4 checker (ext_repair.cpp).
[[nodiscard]] std::unique_ptr<VolumeChecker> make_ext_checker(BlockSource& source, const CheckOptions& options);
/// Makes the NTFS checker (ntfs_repair.cpp).
[[nodiscard]] std::unique_ptr<VolumeChecker> make_ntfs_checker(BlockSource& source, const CheckOptions& options);
/// Makes the HFS+ and HFSX checker (hfsplus_repair.cpp).
[[nodiscard]] std::unique_ptr<VolumeChecker> make_hfsplus_checker(BlockSource& source, const CheckOptions& options);

}  // namespace dc::fs::detail
