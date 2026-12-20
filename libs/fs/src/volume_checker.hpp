// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The base class of the read-only consistency checkers (volume_check.hpp), and the extent ledger that the checkers
/// share: the findings with a limit for each code, the progress and the cancel, the byte reads, and the comparison of
/// the clusters that the files use with the allocation bitmap of the volume.

#include <deckcast/fs/volume_check.hpp>

#include <functional>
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

    /// Gives the options.
    [[nodiscard]] const CheckOptions& options() const noexcept { return options_; }
    /// Gives the source.
    [[nodiscard]] BlockSource& source() noexcept { return source_; }

    ConsistencyReport report_;  ///< The report that run() gives. A subclass sets the facts and the statistics.

private:
    BlockSource& source_;
    const CheckOptions& options_;
    std::unordered_map<std::string, usize> code_index_;  ///< The place of each code in report_.counts.
};

}  // namespace dc::fs::detail
