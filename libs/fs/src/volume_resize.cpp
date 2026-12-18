// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/fs/volume_resize.hpp>

#include "volume_resize_internal.hpp"

#include <algorithm>
#include <bit>
#include <iterator>

namespace dc::fs {
namespace detail {
namespace {

/// The most bytes that one read or write of a move copies.
constexpr u64 kCopyChunk = u64{4} << 20U;

}  // namespace

/// Sets or clears the bit of a cluster. A cluster past the end does nothing.
void ClusterMap::set(u64 c, bool on) noexcept {
    if (c >= count_) {
        return;
    }
    const u64 bit = u64{1} << (c % 64);
    bits_[static_cast<usize>(c / 64)] =
        on ? (bits_[static_cast<usize>(c / 64)] | bit) : (bits_[static_cast<usize>(c / 64)] & ~bit);
}

/// Keeps the bits of the clusters before the new end, and clears the bits after it.
void ClusterMap::resize(u64 count) {
    bits_.resize(static_cast<usize>((count + 63) / 64), 0);
    if (count % 64 != 0) {
        bits_.back() &= (u64{1} << (count % 64)) - 1;
    }
    count_ = count;
}

/// Adds the set bits of the whole words, then of the last part word.
u64 ClusterMap::count_before(u64 end) const noexcept {
    end = std::min(end, count_);
    u64 n = 0;
    for (u64 w = 0; w < end / 64; ++w) {
        n += static_cast<u64>(std::popcount(bits_[static_cast<usize>(w)]));
    }
    if (end % 64 != 0) {
        n += static_cast<u64>(std::popcount(bits_[static_cast<usize>(end / 64)] & ((u64{1} << (end % 64)) - 1)));
    }
    return n;
}

/// Skips whole used words, then finds the first clear bit.
u64 ClusterMap::next_free(u64 from, u64 end) const noexcept {
    end = std::min(end, count_);
    u64 c = from;
    while (c < end) {
        const u64 word = ~bits_[static_cast<usize>(c / 64)] >> (c % 64);
        if (word == 0) {
            c = (c / 64 + 1) * 64;
            continue;
        }
        c += static_cast<u64>(std::countr_zero(word));
        return std::min(c, end);
    }
    return end;
}

/// Looks at the words from the end.
u64 ClusterMap::used_end() const noexcept {
    for (u64 w = bits_.size(); w > 0; --w) {
        if (bits_[static_cast<usize>(w - 1)] != 0) {
            return (w - 1) * 64 + 64 - static_cast<u64>(std::countl_zero(bits_[static_cast<usize>(w - 1)]));
        }
    }
    return 0;
}

/// Finds the move that holds the cluster with a binary search.
u64 ClusterRemap::map(u64 c) const noexcept {
    auto it = std::upper_bound(moves_.begin(), moves_.end(), c, [](u64 v, const ClusterMove& m) { return v < m.from; });
    if (it == moves_.begin()) {
        return c;
    }
    --it;
    return c < it->from + it->count ? it->to + (c - it->from) : c;
}

/// Adds the clusters of each move.
u64 ClusterRemap::moved() const noexcept {
    u64 n = 0;
    for (const auto& m : moves_) {
        n += m.count;
    }
    return n;
}

/// Walks the range: a piece inside a move goes to its new place, a piece between moves stays.
std::vector<ClusterMove> ClusterRemap::pieces(u64 first, u64 count) const {
    std::vector<ClusterMove> out;
    const u64 end = first + count;
    auto it =
        std::upper_bound(moves_.begin(), moves_.end(), first, [](u64 v, const ClusterMove& m) { return v < m.from; });
    if (it != moves_.begin() && std::prev(it)->from + std::prev(it)->count > first) {
        --it;
    }
    u64 c = first;
    while (c < end) {
        if (it != moves_.end() && it->from <= c) {
            const u64 stop = std::min(end, it->from + it->count);
            out.push_back({c, it->to + (c - it->from), stop - c});
            c = stop;
            ++it;
        } else {
            const u64 stop = it != moves_.end() ? std::min(end, it->from) : end;
            out.push_back({c, c, stop - c});
            c = stop;
        }
    }
    return out;
}

/// Reads through the drive at the offset of the volume.
Result<void> ClusterResizer::read_at(u64 at, std::span<u8> out) {
    return drive_.read(offset_ + at, out);
}

/// Writes through the drive at the offset of the volume.
Result<void> ClusterResizer::write_at(u64 at, std::span<const u8> data) {
    return drive_.write(offset_ + at, data);
}

/// Calls the progress function, when there is one.
void ClusterResizer::report(f64 value) const {
    if (progress_ != nullptr && *progress_) {
        (*progress_)(std::clamp(value, 0.0, 1.0));
    }
}

/// Reads the cancel flag.
Result<void> ClusterResizer::check_cancel() const {
    if (cancel_ != nullptr && cancel_->load()) {
        return fail(ErrorCode::conflict, "The resize was stopped");
    }
    return {};
}

/// Checks the size, runs apply() and gives the facts of the volume after it.
Result<ResizeReport> ClusterResizer::resize(u64 new_bytes, const std::function<void(f64)>& progress,
                                            const std::atomic<bool>* cancel) {
    progress_ = &progress;
    cancel_ = cancel;
    const ResizeLimits l = limits();
    if (new_bytes % drive_.sector_size() != 0) {
        return fail(ErrorCode::invalid_argument, "The new size is not a multiple of the sector size");
    }
    if (new_bytes < l.min_bytes) {
        return fail(ErrorCode::invalid_argument, "The " + l.file_system + " volume cannot be smaller than " +
                                                     std::to_string(l.min_bytes) + " bytes");
    }
    if (new_bytes > l.max_bytes) {
        return fail(ErrorCode::invalid_argument,
                    "The " + l.file_system + " volume cannot be larger than " + std::to_string(l.max_bytes) + " bytes");
    }
    if (offset_ + new_bytes > drive_.size()) {
        return fail(ErrorCode::invalid_argument, "The drive ends before the new end of the volume");
    }
    report(0.0);
    if (auto r = apply(new_bytes); !r.ok()) {
        return r.error();
    }
    if (auto f = drive_.flush(); !f.ok()) {
        return f.error();
    }
    report(1.0);
    ResizeReport out;
    out.file_system = l.file_system;
    out.old_bytes = bytes_;
    out.new_bytes = new_bytes;
    out.moved_bytes = moved_bytes_;
    out.clusters = cluster_count();
    out.free_bytes =
        (cluster_count() - std::min(cluster_count(), used_.count_before(cluster_count()))) * cluster_bytes_;
    return out;
}

/// Walks the used clusters after keep in order and gives each the lowest free cluster before keep. Runs that are
/// next to each other at both places join.
Result<ClusterRemap> ClusterResizer::plan_moves(u64 keep) {
    std::vector<ClusterMove> moves;
    u64 cursor = 0;
    for (u64 c = keep; c < used_.size(); ++c) {
        if (!used_.used(c)) {
            continue;
        }
        const u64 to = used_.next_free(cursor, keep);
        if (to >= keep) {
            return fail(ErrorCode::invalid_argument, "The volume has too few free clusters for the new size");
        }
        used_.set(to, true);
        cursor = to + 1;
        if (!moves.empty() && moves.back().from + moves.back().count == c &&
            moves.back().to + moves.back().count == to) {
            ++moves.back().count;
        } else {
            moves.push_back({c, to, 1});
        }
    }
    for (const auto& m : moves) {
        for (u64 i = 0; i < m.count; ++i) {
            used_.set(m.from + i, false);
        }
    }
    return ClusterRemap(std::move(moves));
}

/// Reads and writes each run in chunks of at most 4 MiB.
Result<void> ClusterResizer::copy_moves(const ClusterRemap& remap, f64 from, f64 to) {
    const u64 total = remap.moved() * cluster_bytes_;
    u64 done = 0;
    std::vector<u8> buffer;
    for (const auto& m : remap.moves()) {
        if (auto c = check_cancel(); !c.ok()) {
            return c.error();
        }
        const u64 bytes = m.count * cluster_bytes_;
        for (u64 at = 0; at < bytes; at += kCopyChunk) {
            buffer.resize(static_cast<usize>(std::min(kCopyChunk, bytes - at)));
            if (auto r = read_at(cluster_offset(m.from) + at, buffer); !r.ok()) {
                return r.error();
            }
            if (auto w = write_at(cluster_offset(m.to) + at, buffer); !w.ok()) {
                return w.error();
            }
            done += buffer.size();
            report(from + (to - from) * static_cast<f64>(done) / static_cast<f64>(std::max<u64>(total, 1)));
        }
    }
    moved_bytes_ += total;
    return {};
}

/// Finds the runs of used clusters from the end, and copies each run from its end, so that no byte is overwritten
/// before it is copied (the new place is later).
Result<void> ClusterResizer::shift_clusters(u64 delta, u64 extra_from, f64 from, f64 to) {
    const u64 total = used_.count_before(used_.size()) * cluster_bytes_ + (cluster_offset(0) - extra_from);
    u64 done = 0;
    std::vector<u8> buffer;
    /// Copies the bytes [a, b) of the volume to delta bytes later, the end first.
    const auto move_range = [&](u64 a, u64 b) -> Result<void> {
        u64 end = b;
        while (end > a) {
            const u64 n = std::min(kCopyChunk, end - a);
            buffer.resize(static_cast<usize>(n));
            if (auto r = read_at(end - n, buffer); !r.ok()) {
                return r.error();
            }
            if (auto w = write_at(end - n + delta, buffer); !w.ok()) {
                return w.error();
            }
            end -= n;
            done += n;
            report(from + (to - from) * static_cast<f64>(done) / static_cast<f64>(std::max<u64>(total, 1)));
        }
        return {};
    };
    u64 c = used_.used_end();
    while (c > 0) {
        const u64 last = c;
        while (c > 0 && used_.used(c - 1)) {
            --c;
        }
        if (c < last) {
            if (auto r = move_range(cluster_offset(c), cluster_offset(last)); !r.ok()) {
                return r.error();
            }
            moved_bytes_ += (last - c) * cluster_bytes_;
        }
        while (c > 0 && !used_.used(c - 1)) {
            --c;
        }
    }
    if (extra_from < cluster_offset(0)) {
        return move_range(extra_from, cluster_offset(0));
    }
    return {};
}

/// Finds a free cluster with the map.
Result<u64> ClusterResizer::take_cluster(u64 from, u64 end) {
    const u64 c = used_.next_free(from, end);
    if (c >= end) {
        return fail(ErrorCode::invalid_argument, "The volume has no free cluster for its structures");
    }
    used_.set(c, true);
    return c;
}

namespace {

/// Reads the first sector of the volume and makes the resizer of its file system.
Result<std::unique_ptr<ClusterResizer>> open_resizer(RawDrive& drive, u64 offset, u64 bytes) {
    const u32 sb = drive.sector_size();
    if (sb == 0 || offset % sb != 0 || bytes % sb != 0 || bytes < sb || offset + bytes > drive.size()) {
        return fail(ErrorCode::invalid_argument, "The volume is not inside the drive, or not on whole sectors");
    }
    std::vector<u8> boot(std::max<u32>(sb, 512));
    if (auto r = drive.read(offset, boot); !r.ok()) {
        return r.error();
    }
    for (auto* make : {&make_fat_resizer, &make_exfat_resizer, &make_ntfs_resizer}) {
        if (auto resizer = (*make)(drive, offset, bytes, boot)) {
            if (auto l = resizer->load(); !l.ok()) {
                return l.error();
            }
            return resizer;
        }
    }
    return fail(ErrorCode::unsupported, "Dub can resize only FAT12, FAT16, FAT32, exFAT and NTFS volumes");
}

}  // namespace
}  // namespace detail

/// Tries each resizer on the first sector.
bool can_resize_volume(RawDrive& drive, u64 offset) {
    const u32 sb = drive.sector_size();
    if (sb == 0 || offset % sb != 0 || offset + sb > drive.size()) {
        return false;
    }
    std::vector<u8> boot(std::max<u32>(sb, 512));
    if (!drive.read(offset, boot).ok()) {
        return false;
    }
    const u64 bytes = drive.size() - offset;
    return detail::make_fat_resizer(drive, offset, bytes, boot) != nullptr ||
           detail::make_exfat_resizer(drive, offset, bytes, boot) != nullptr ||
           detail::make_ntfs_resizer(drive, offset, bytes, boot) != nullptr;
}

/// Loads the volume and gives its limits.
Result<ResizeLimits> volume_resize_limits(RawDrive& drive, u64 offset, u64 bytes) {
    auto resizer = detail::open_resizer(drive, offset, bytes);
    if (!resizer.ok()) {
        return resizer.error();
    }
    return resizer.value()->limits();
}

/// Loads the volume and resizes it.
Result<ResizeReport> resize_volume(RawDrive& drive, u64 offset, u64 old_bytes, u64 new_bytes,
                                   const std::function<void(f64)>& progress, const std::atomic<bool>* cancel) {
    auto resizer = detail::open_resizer(drive, offset, old_bytes);
    if (!resizer.ok()) {
        return resizer.error();
    }
    return resizer.value()->resize(new_bytes, progress, cancel);
}

}  // namespace dc::fs
