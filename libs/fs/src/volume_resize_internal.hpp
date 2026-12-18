// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The parts of the resize of a volume (volume_resize.hpp) that FAT, exFAT and NTFS share: the map of the used
/// clusters, the move of the clusters after a new end to free clusters before it, the move of the cluster area to a
/// later place, and the steps of a resize (limits, checks, progress, cancel). Each file system is one subclass of
/// ClusterResizer.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/removable_drive.hpp>
#include <deckcast/fs/volume_resize.hpp>

#include <algorithm>
#include <atomic>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace dc::fs::detail {

/// One bit for each cluster: set when the cluster is used.
class ClusterMap {
public:
    /// Makes a map of count free clusters.
    explicit ClusterMap(u64 count = 0) : bits_(static_cast<usize>((count + 63) / 64), 0), count_(count) {}

    /// Gives the clusters of the map.
    [[nodiscard]] u64 size() const noexcept { return count_; }
    /// Tells if a cluster is used. A cluster past the end is not used.
    [[nodiscard]] bool used(u64 c) const noexcept {
        return c < count_ && ((bits_[static_cast<usize>(c / 64)] >> (c % 64)) & 1U) != 0;
    }
    /// Marks a cluster as used or free.
    void set(u64 c, bool on) noexcept;
    /// Changes the clusters of the map: new clusters are free, clusters past the new end go.
    void resize(u64 count);
    /// Counts the used clusters before a cluster.
    [[nodiscard]] u64 count_before(u64 end) const noexcept;
    /// Gives the first free cluster at or after from and before end, or end when there is none.
    [[nodiscard]] u64 next_free(u64 from, u64 end) const noexcept;
    /// Gives the last used cluster plus one, or 0 when no cluster is used.
    [[nodiscard]] u64 used_end() const noexcept;

private:
    std::vector<u64> bits_;
    u64 count_{0};
};

/// A run of moved clusters: count clusters from one place to another. The numbers are indexes of the map (cluster
/// numbers less the first cluster number of the file system).
struct ClusterMove {
    u64 from{0};   ///< The first old cluster.
    u64 to{0};     ///< The first new cluster.
    u64 count{0};  ///< The clusters.
};

/// The moves of a shrink, sorted by the old cluster, with a lookup of the new place of a cluster.
class ClusterRemap {
public:
    /// Makes the remap of a list of moves (sorted by from, with no overlap).
    explicit ClusterRemap(std::vector<ClusterMove> moves = {}) : moves_(std::move(moves)) {}
    /// Gives the new place of a cluster index: the same index when it did not move.
    [[nodiscard]] u64 map(u64 c) const noexcept;
    /// Tells if no cluster moved.
    [[nodiscard]] bool empty() const noexcept { return moves_.empty(); }
    /// Gives the moves.
    [[nodiscard]] const std::vector<ClusterMove>& moves() const noexcept { return moves_; }
    /// Gives the clusters that moved.
    [[nodiscard]] u64 moved() const noexcept;
    /// Splits a range of count clusters from first at the edges of the moves, and gives each piece with its new
    /// place (from is the old place).
    [[nodiscard]] std::vector<ClusterMove> pieces(u64 first, u64 count) const;

private:
    std::vector<ClusterMove> moves_;
};

/// The steps of the resize of one volume. A subclass reads the volume in load(), gives its limits and makes the
/// change in apply(). The base class keeps the map of the used clusters, moves clusters, reports the progress and
/// reads the cancel flag.
class ClusterResizer {
public:
    /// Keeps the drive and the place of the volume.
    ClusterResizer(RawDrive& drive, u64 offset, u64 bytes) noexcept : drive_(drive), offset_(offset), bytes_(bytes) {}
    /// Frees the resizer.
    virtual ~ClusterResizer() = default;
    ClusterResizer(const ClusterResizer&) = delete;
    ClusterResizer& operator=(const ClusterResizer&) = delete;

    /// Reads the structures of the volume and makes the map of the used clusters.
    [[nodiscard]] virtual Result<void> load() = 0;
    /// Gives the sizes that the file system allows.
    [[nodiscard]] virtual ResizeLimits limits() const = 0;

    /// Checks the new size against the limits, then calls apply() and fills in the report.
    [[nodiscard]] Result<ResizeReport> resize(u64 new_bytes, const std::function<void(f64)>& progress,
                                              const std::atomic<bool>* cancel);

protected:
    /// Makes the change to new_bytes. The size is inside the limits and a multiple of the sector size.
    [[nodiscard]] virtual Result<void> apply(u64 new_bytes) = 0;
    /// Gives the clusters and the free bytes after apply().
    [[nodiscard]] virtual u64 cluster_count() const noexcept = 0;
    /// Gives the free clusters after apply(). The default counts the clear bits of the map.
    [[nodiscard]] virtual u64 free_clusters() const noexcept {
        return cluster_count() - std::min(cluster_count(), used_.count_before(cluster_count()));
    }

    /// Gives the byte offset (from the start of the volume) of a cluster index of the map.
    [[nodiscard]] virtual u64 cluster_offset(u64 index) const noexcept = 0;

    /// Reads bytes at a byte offset of the volume.
    [[nodiscard]] Result<void> read_at(u64 at, std::span<u8> out);
    /// Writes bytes at a byte offset of the volume.
    [[nodiscard]] Result<void> write_at(u64 at, std::span<const u8> data);
    /// Writes bytes at any byte offset of the volume: the sectors at the two edges are read first, so that the other
    /// bytes in them stay as they are.
    [[nodiscard]] Result<void> patch_at(u64 at, std::span<const u8> data);

    /// Plans the move of each used cluster at or after keep to the first free clusters before keep, and marks the
    /// new places used and the old places free. It fails with invalid_argument when the free clusters are too few.
    [[nodiscard]] Result<ClusterRemap> plan_moves(u64 keep);
    /// Copies the data of the moves (the old places stay as they are). The cancel stops it between runs: the volume
    /// is still valid then, because nothing points to the new places yet.
    [[nodiscard]] Result<void> copy_moves(const ClusterRemap& remap, f64 from, f64 to);
    /// Copies the used clusters (and the bytes from extra_from to the first cluster, for example the root folder of
    /// FAT16) to delta bytes later, the last cluster first. The cancel is not read: the volume is not valid during
    /// the move.
    [[nodiscard]] Result<void> shift_clusters(u64 delta, u64 extra_from, f64 from, f64 to);
    /// Takes the first free cluster at or after from and before end, and marks it used. It fails with
    /// invalid_argument when there is none.
    [[nodiscard]] Result<u64> take_cluster(u64 from, u64 end);

    /// Reports a progress from 0 to 1.
    void report(f64 value) const;
    /// Fails with conflict when the cancel flag is set.
    [[nodiscard]] Result<void> check_cancel() const;

    RawDrive& drive_;
    u64 offset_;
    u64 bytes_;
    u64 cluster_bytes_{0};
    ClusterMap used_;
    u64 moved_bytes_{0};

private:
    const std::function<void(f64)>* progress_{nullptr};
    const std::atomic<bool>* cancel_{nullptr};
};

/// Makes the resizer of a FAT12, FAT16 or FAT32 volume, or nothing when the boot sector is not FAT.
[[nodiscard]] std::unique_ptr<ClusterResizer> make_fat_resizer(RawDrive& drive, u64 offset, u64 bytes,
                                                               std::span<const u8> boot);
/// Makes the resizer of an exFAT volume, or nothing when the boot sector is not exFAT.
[[nodiscard]] std::unique_ptr<ClusterResizer> make_exfat_resizer(RawDrive& drive, u64 offset, u64 bytes,
                                                                 std::span<const u8> boot);
/// Makes the resizer of an NTFS volume, or nothing when the boot sector is not NTFS.
[[nodiscard]] std::unique_ptr<ClusterResizer> make_ntfs_resizer(RawDrive& drive, u64 offset, u64 bytes,
                                                                std::span<const u8> boot);
/// Makes the resizer of an ext2, ext3 or ext4 volume, or nothing when the start has no ext superblock.
[[nodiscard]] std::unique_ptr<ClusterResizer> make_ext_resizer(RawDrive& drive, u64 offset, u64 bytes,
                                                               std::span<const u8> head);
/// Makes the resizer of an HFS+ or HFSX volume, or nothing when the start has no HFS+ volume header.
[[nodiscard]] std::unique_ptr<ClusterResizer> make_hfsplus_resizer(RawDrive& drive, u64 offset, u64 bytes,
                                                                   std::span<const u8> head);
/// Makes the resizer of an XFS volume (grow only), or nothing when the start has no XFS superblock.
[[nodiscard]] std::unique_ptr<ClusterResizer> make_xfs_resizer(RawDrive& drive, u64 offset, u64 bytes,
                                                               std::span<const u8> head);
/// Makes the resizer of a Linux swap area, or nothing when the start has no swap signature.
[[nodiscard]] std::unique_ptr<ClusterResizer> make_swap_resizer(RawDrive& drive, u64 offset, u64 bytes,
                                                                std::span<const u8> head);

}  // namespace dc::fs::detail
