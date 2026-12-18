// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

/// @file
/// The resize of an exFAT volume (volume_resize.hpp), from the exFAT file system specification that Microsoft
/// published in 2019.

#include <deckcast/fs/volume_format.hpp>

#include "le_bytes.hpp"
#include "volume_resize_internal.hpp"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <optional>
#include <set>

namespace dc::fs::detail {
namespace {

/// The entry types that the resize reads.
constexpr u8 kTypeBitmap = 0x81;
constexpr u8 kTypeUpcase = 0x82;
constexpr u8 kTypeLabel = 0x83;
constexpr u8 kTypeFile = 0x85;
constexpr u8 kTypeStream = 0xC0;
constexpr u8 kTypeVendorAllocation = 0xE1;
/// The flags of a secondary entry: clusters are allocated, and they follow each other with no FAT chain.
constexpr u8 kAllocationPossible = 0x01;
constexpr u8 kNoFatChain = 0x02;
/// The FAT values of the end of a chain and of a bad cluster.
constexpr u32 kEndOfChain = 0xFFFFFFFF;
constexpr u32 kBad = 0xFFFFFFF7;
/// The most clusters of exFAT.
constexpr u64 kMaxClusters = 0xFFFFFFF5;

/// Gives the checksum of an entry set, without bytes 2 and 3 of the File entry.
u16 set_checksum(std::span<const u8> set) noexcept {
    u16 sum = 0;
    for (usize i = 0; i < set.size(); ++i) {
        if (i == 2 || i == 3) {
            continue;
        }
        sum = static_cast<u16>(((sum & 1U) != 0 ? 0x8000U : 0U) + (sum >> 1U) + set[i]);
    }
    return sum;
}

/// A folder: its clusters and its entries.
struct Folder {
    std::vector<u64> clusters;  ///< The cluster numbers, in order.
    bool contiguous{false};     ///< The clusters follow each other with no FAT chain.
    std::vector<u8> bytes;      ///< The entries.
    bool changed{false};        ///< The entries changed.
};

/// A list of clusters that an entry points to: a file, a folder, the bitmap, the up-case table, or the root folder
/// (no entry).
struct Stream {
    usize folder{0};                 ///< The folder that holds the entry.
    usize entry{0};                  ///< The byte offset of the entry with the first cluster.
    usize set{SIZE_MAX};             ///< The byte offset of the File entry of the set, for its checksum.
    std::vector<u64> clusters;       ///< The cluster numbers, in order.
    bool contiguous{false};          ///< NoFatChain.
    std::optional<usize> subfolder;  ///< The index of the folder that this stream holds.
};

/// The resize of one exFAT volume.
class ExfatResizer final : public ClusterResizer {
public:
    /// Keeps the boot sector.
    ExfatResizer(RawDrive& drive, u64 offset, u64 bytes, std::span<const u8> boot)
        : ClusterResizer(drive, offset, bytes), boot_(boot.begin(), boot.end()) {}

    /// Checks the name, the signature and the fields of the boot sector.
    [[nodiscard]] bool accepts(u32 drive_sector) {
        const u8* b = boot_.data();
        if (std::memcmp(b + 3, "EXFAT   ", 8) != 0 || b[510] != 0x55 || b[511] != 0xAA) {
            return false;
        }
        if (b[108] < 9 || b[108] > 12 || b[109] > 25 - b[108]) {
            return false;
        }
        bps_ = u32{1} << b[108];
        spc_ = u32{1} << b[109];
        sectors_ = le64(b + 72);
        fat_offset_ = le32(b + 80);
        fat_sectors_ = le32(b + 84);
        heap_ = le32(b + 88);
        clusters_ = le32(b + 92);
        root_ = le32(b + 96);
        fats_ = b[110];
        cluster_bytes_ = u64{spc_} * bps_;
        return bps_ == drive_sector && sectors_ * bps_ <= bytes_ && fat_offset_ >= 24 && fat_sectors_ != 0 &&
               heap_ >= fat_offset_ + fat_sectors_ && u64{heap_} + clusters_ * u64{spc_} <= sectors_;
    }

    /// Reads the boot region, the FAT, the folders (from the root folder down) and the allocation bitmap.
    Result<void> load() override {
        if (fats_ != 1) {
            return fail(ErrorCode::unsupported, "Dub can resize only exFAT volumes with one FAT");
        }
        if ((u64{clusters_} + 2) * 4 > u64{fat_sectors_} * bps_) {
            return fail(ErrorCode::parse, "The exFAT FAT is too small for the clusters of the volume");
        }
        std::vector<u8> fat(static_cast<usize>(((u64{clusters_} + 2) * 4 + bps_ - 1) / bps_ * bps_));
        if (auto r = read_at(u64{fat_offset_} * bps_, fat); !r.ok()) {
            return r.error();
        }
        next_.resize(clusters_ + 2);
        for (u64 c = 0; c < next_.size(); ++c) {
            next_[static_cast<usize>(c)] = le32(fat.data() + c * 4);
        }
        if (!valid(root_)) {
            return fail(ErrorCode::parse, "The exFAT root folder is outside the volume");
        }
        Folder root{chain(root_, 0), false, {}, false};
        if (auto r = read_folder(root); !r.ok()) {
            return r.error();
        }
        folders_.push_back(std::move(root));
        std::set<u64> seen{root_};
        for (usize f = 0; f < folders_.size(); ++f) {
            if (auto r = scan(f, seen); !r.ok()) {
                return r.error();
            }
        }
        if (!bitmap_) {
            return fail(ErrorCode::parse, "The exFAT volume has no allocation bitmap");
        }
        const Stream& bitmap = streams_[*bitmap_];
        std::vector<u8> bits(static_cast<usize>(bitmap.clusters.size() * cluster_bytes_));
        for (usize i = 0; i < bitmap.clusters.size(); ++i) {
            auto part =
                std::span<u8>(bits).subspan(static_cast<usize>(i * cluster_bytes_), static_cast<usize>(cluster_bytes_));
            if (auto r = read_at(cluster_offset(bitmap.clusters[i] - 2), part); !r.ok()) {
                return r.error();
            }
        }
        if (bits.size() * 8 < clusters_) {
            return fail(ErrorCode::parse, "The exFAT allocation bitmap is too small");
        }
        used_ = ClusterMap(clusters_);
        for (u64 c = 0; c < clusters_; ++c) {
            if (((bits[static_cast<usize>(c / 8)] >> (c % 8)) & 1U) != 0) {
                used_.set(c, true);
            }
        }
        // Each cluster of a structure is used, also when the bitmap does not say so.
        for (const auto& s : streams_) {
            for (const u64 c : s.clusters) {
                used_.set(c - 2, true);
            }
        }
        for (const u64 c : folders_[0].clusters) {
            used_.set(c - 2, true);
        }
        return {};
    }

    /// The used clusters and the cluster count of exFAT give the sizes.
    ResizeLimits limits() const override {
        ResizeLimits l;
        l.file_system = "exFAT";
        l.bytes = sectors_ * bps_;
        l.cluster_bytes = static_cast<u32>(cluster_bytes_);
        const u64 used = used_.count_before(used_.size());
        l.used_bytes = used * cluster_bytes_;
        l.min_bytes = std::min(l.bytes, (u64{heap_} + (used + 1) * spc_) * bps_);
        const u64 fat_high = ((kMaxClusters + 2) * 4 + bps_ - 1) / bps_;
        l.max_bytes = std::max(
            l.bytes,
            (u64{heap_} + round_up(fat_high - std::min<u64>(fat_high, fat_sectors_)) + kMaxClusters * spc_) * bps_);
        return l;
    }

protected:
    /// Moves the clusters after the new end (shrink) or the cluster heap (a larger FAT), changes the streams that
    /// point to moved clusters, sizes the bitmap, then writes the folders, the bitmap, the FAT and the boot regions.
    Result<void> apply(u64 new_bytes) override {
        const u64 sectors = new_bytes / bps_;
        u64 heap = heap_;
        u64 fat = fat_sectors_;
        u64 clusters = 0;
        for (int i = 0; i < 8; ++i) {
            clusters = sectors > heap ? std::min((sectors - heap) / spc_, kMaxClusters) : 0;
            const u64 need = ((clusters + 2) * 4 + bps_ - 1) / bps_;
            if (need <= fat) {
                break;
            }
            heap = heap_ + round_up(need - fat_sectors_);
            fat = heap - fat_offset_;
        }
        if (clusters < 1) {
            return fail(ErrorCode::invalid_argument, "The new size leaves no cluster");
        }
        if (clusters < clusters_) {
            auto remap = plan_moves(clusters);
            if (!remap.ok()) {
                return remap.error();
            }
            if (auto r = copy_moves(remap.value(), 0.0, 0.8); !r.ok()) {
                return r.error();
            }
            remap_streams(remap.value());
            used_.resize(clusters);
        } else {
            used_.resize(clusters);
            if (heap > heap_) {
                if (auto r = shift_clusters((heap - heap_) * bps_, cluster_offset(0), 0.0, 0.8); !r.ok()) {
                    return r.error();
                }
                heap_ = static_cast<u32>(heap);
                fat_sectors_ = static_cast<u32>(fat);
            }
        }
        clusters_ = static_cast<u32>(clusters);
        sectors_ = sectors;
        if (auto r = size_bitmap(); !r.ok()) {
            return r.error();
        }
        if (auto r = write_folders(); !r.ok()) {
            return r.error();
        }
        if (auto r = write_bitmap(); !r.ok()) {
            return r.error();
        }
        if (auto r = write_fat(); !r.ok()) {
            return r.error();
        }
        report(0.9);
        return write_boot();
    }

    /// The clusters after apply().
    u64 cluster_count() const noexcept override { return clusters_; }

    /// Cluster index 0 is cluster 2, at the start of the cluster heap.
    u64 cluster_offset(u64 index) const noexcept override { return (u64{heap_} + index * spc_) * bps_; }

private:
    /// Rounds sectors up to whole clusters, so that the heap keeps its alignment.
    [[nodiscard]] u64 round_up(u64 sectors) const noexcept { return (sectors + spc_ - 1) / spc_ * spc_; }

    /// Tells if a number is a cluster of the volume.
    [[nodiscard]] bool valid(u64 c) const noexcept { return c >= 2 && c < u64{clusters_} + 2; }

    /// Gives the clusters of a stream: count clusters from first, or the FAT chain from first when count is 0 (or
    /// for a stream with a FAT chain, the first count clusters of the chain).
    [[nodiscard]] std::vector<u64> chain(u64 first, u64 count) const {
        std::vector<u64> out;
        u64 c = first;
        while (valid(c) && out.size() < clusters_ && (count == 0 || out.size() < count)) {
            out.push_back(c);
            c = next_[static_cast<usize>(c)];
        }
        return out;
    }

    /// Reads the clusters of a folder.
    Result<void> read_folder(Folder& folder) {
        folder.bytes.assign(static_cast<usize>(folder.clusters.size() * cluster_bytes_), 0);
        for (usize i = 0; i < folder.clusters.size(); ++i) {
            auto part = std::span<u8>(folder.bytes)
                            .subspan(static_cast<usize>(i * cluster_bytes_), static_cast<usize>(cluster_bytes_));
            if (auto r = read_at(cluster_offset(folder.clusters[i] - 2), part); !r.ok()) {
                return r.error();
            }
        }
        return {};
    }

    /// Adds a stream from an entry with the generic layout (first cluster at byte 20, data length at byte 24).
    usize add_stream(usize folder, usize entry, usize set, bool contiguous) {
        const u8* e = folders_[folder].bytes.data() + entry;
        const u64 first = le32(e + 20);
        const u64 count = (le64(e + 24) + cluster_bytes_ - 1) / cluster_bytes_;
        Stream s;
        s.folder = folder;
        s.entry = entry;
        s.set = set;
        s.contiguous = contiguous;
        if (count != 0 && valid(first)) {
            if (contiguous) {
                for (u64 i = 0; i < count && valid(first + i); ++i) {
                    s.clusters.push_back(first + i);
                }
            } else {
                s.clusters = chain(first, count);
            }
        }
        streams_.push_back(std::move(s));
        return streams_.size() - 1;
    }

    /// Reads the entries of one folder: the bitmap and the up-case table (in the root folder), the streams of the
    /// files and folders, and the vendor allocations. Each new subfolder is read and added to the list.
    Result<void> scan(usize index, std::set<u64>& seen) {
        const usize size = folders_[index].bytes.size();
        for (usize at = 0; at + 32 <= size; at += 32) {
            const u8 type = folders_[index].bytes[at];
            if (type == 0) {
                break;
            }
            if ((type & 0x80U) == 0) {
                continue;
            }
            if (type == kTypeBitmap) {
                if ((folders_[index].bytes[at + 1] & 1U) == 0 && !bitmap_ && index == 0) {
                    bitmap_ = add_stream(index, at, SIZE_MAX, false);
                }
                continue;
            }
            if (type == kTypeUpcase && index == 0) {
                add_stream(index, at, SIZE_MAX, false);
                continue;
            }
            if (type == kTypeLabel || (type & 0x40U) != 0) {
                continue;  // A label has no clusters; secondary entries belong to the set before them.
            }
            if ((type & 0x20U) != 0) {
                if (le32(folders_[index].bytes.data() + at + 20) != 0) {
                    return fail(ErrorCode::unsupported, "The exFAT volume has a benign entry with clusters");
                }
                continue;
            }
            if (type != kTypeFile) {
                return fail(ErrorCode::unsupported, "The exFAT volume has an entry type that Dub does not know");
            }
            const usize count = folders_[index].bytes[at + 1];
            if (at + 32 * (count + 1) > size) {
                return fail(ErrorCode::parse, "An exFAT entry set runs past the end of its folder");
            }
            const bool is_folder = (le16(folders_[index].bytes.data() + at + 4) & 0x10U) != 0;
            for (usize i = 1; i <= count; ++i) {
                const usize e = at + 32 * i;
                const u8 st = folders_[index].bytes[e];
                const u8 flags = folders_[index].bytes[e + 1];
                if ((st != kTypeStream && st != kTypeVendorAllocation) || (flags & kAllocationPossible) == 0) {
                    continue;
                }
                const usize s = add_stream(index, e, at, (flags & kNoFatChain) != 0);
                if (st != kTypeStream || !is_folder || streams_[s].clusters.empty() ||
                    !seen.insert(streams_[s].clusters.front()).second) {
                    continue;
                }
                Folder sub{streams_[s].clusters, streams_[s].contiguous, {}, false};
                if (auto r = read_folder(sub); !r.ok()) {
                    return r.error();
                }
                folders_.push_back(std::move(sub));
                streams_[s].subfolder = folders_.size() - 1;
            }
            at += 32 * count;
        }
        return {};
    }

    /// Writes the first cluster of a stream and marks its folder changed. A contiguous stream whose clusters no
    /// longer follow each other gets a FAT chain.
    void set_stream(Stream& s, std::vector<u64> clusters) {
        Folder& folder = folders_[s.folder];
        u8* e = folder.bytes.data() + s.entry;
        if (s.contiguous) {
            for (usize i = 1; i < clusters.size(); ++i) {
                if (clusters[i] != clusters[i - 1] + 1) {
                    s.contiguous = false;
                    e[1] = static_cast<u8>(e[1] & ~kNoFatChain);
                    break;
                }
            }
        }
        put_le32(e + 20, clusters.empty() ? 0U : static_cast<u32>(clusters.front()));
        s.clusters = std::move(clusters);
        folder.changed = true;
        if (s.subfolder) {
            folders_[*s.subfolder].clusters = s.clusters;
            folders_[*s.subfolder].contiguous = s.contiguous;
        }
    }

    /// Gives each stream, folder and the root folder the new places of its clusters.
    void remap_streams(const ClusterRemap& remap) {
        const auto moved = [&](const std::vector<u64>& list) {
            std::vector<u64> out;
            out.reserve(list.size());
            for (const u64 c : list) {
                out.push_back(remap.map(c - 2) + 2);
            }
            return out;
        };
        for (auto& s : streams_) {
            auto now = moved(s.clusters);
            if (now != s.clusters) {
                set_stream(s, std::move(now));
            }
        }
        folders_[0].clusters = moved(folders_[0].clusters);
        root_ = static_cast<u32>(folders_[0].clusters.front());
    }

    /// Gives the bitmap the clusters for its new size: it takes free clusters, or frees its last clusters.
    Result<void> size_bitmap() {
        Stream& s = streams_[*bitmap_];
        const u64 bytes = (u64{clusters_} + 7) / 8;
        const u64 need = (bytes + cluster_bytes_ - 1) / cluster_bytes_;
        std::vector<u64> list = s.clusters;
        while (list.size() > need) {
            used_.set(list.back() - 2, false);
            list.pop_back();
        }
        while (list.size() < need) {
            auto c = take_cluster(list.empty() ? 0 : list.back() - 1, clusters_);
            if (!c.ok()) {
                c = take_cluster(0, clusters_);
            }
            if (!c.ok()) {
                return c.error();
            }
            list.push_back(c.value() + 2);
        }
        if (list != s.clusters) {
            set_stream(s, std::move(list));
        }
        put_le64(folders_[s.folder].bytes.data() + s.entry + 24, bytes);
        folders_[s.folder].changed = true;
        return {};
    }

    /// Writes each changed folder to its clusters, with the checksum of each set whose stream changed.
    Result<void> write_folders() {
        for (const auto& s : streams_) {
            if (s.set == SIZE_MAX) {
                continue;
            }
            auto& bytes = folders_[s.folder].bytes;
            const usize length = 32 * (usize{bytes[s.set + 1]} + 1);
            put_le16(bytes.data() + s.set + 2, set_checksum(std::span<const u8>(bytes).subspan(s.set, length)));
        }
        folders_[0].changed = true;
        for (const auto& f : folders_) {
            if (!f.changed) {
                continue;
            }
            for (usize i = 0; i < f.clusters.size(); ++i) {
                auto part = std::span<const u8>(f.bytes).subspan(static_cast<usize>(i * cluster_bytes_),
                                                                 static_cast<usize>(cluster_bytes_));
                if (auto w = write_at(cluster_offset(f.clusters[i] - 2), part); !w.ok()) {
                    return w.error();
                }
            }
        }
        return {};
    }

    /// Writes the bits of the map to the clusters of the bitmap, with zeros after the last cluster.
    Result<void> write_bitmap() {
        const Stream& s = streams_[*bitmap_];
        std::vector<u8> bits(static_cast<usize>(s.clusters.size() * cluster_bytes_), 0);
        for (u64 c = 0; c < clusters_; ++c) {
            if (used_.used(c)) {
                bits[static_cast<usize>(c / 8)] |= static_cast<u8>(1U << (c % 8));
            }
        }
        for (usize i = 0; i < s.clusters.size(); ++i) {
            auto part = std::span<const u8>(bits).subspan(static_cast<usize>(i * cluster_bytes_),
                                                          static_cast<usize>(cluster_bytes_));
            if (auto w = write_at(cluster_offset(s.clusters[i] - 2), part); !w.ok()) {
                return w.error();
            }
        }
        return {};
    }

    /// Writes a new FAT: the media entries, the bad clusters before the end, and a chain for each stream with a
    /// FAT chain and for the root folder. The rest is 0.
    Result<void> write_fat() {
        std::vector<u8> fat(static_cast<usize>(u64{fat_sectors_} * bps_), 0);
        put_le32(fat.data(), next_[0]);
        put_le32(fat.data() + 4, next_[1]);
        for (u64 c = 2; c < std::min<u64>(next_.size(), u64{clusters_} + 2); ++c) {
            if (next_[static_cast<usize>(c)] == kBad && !used_.used(c - 2)) {
                put_le32(fat.data() + c * 4, kBad);
            }
        }
        /// Writes the chain of a list of clusters.
        const auto put_chain = [&](const std::vector<u64>& list) {
            for (usize i = 0; i < list.size(); ++i) {
                put_le32(fat.data() + list[i] * 4, i + 1 < list.size() ? static_cast<u32>(list[i + 1]) : kEndOfChain);
            }
        };
        for (const auto& s : streams_) {
            if (!s.contiguous) {
                put_chain(s.clusters);
            }
        }
        put_chain(folders_[0].clusters);
        return write_at(u64{fat_offset_} * bps_, fat);
    }

    /// Writes the new fields to the main and the backup boot regions, with a new checksum.
    Result<void> write_boot() {
        std::vector<u8> region(static_cast<usize>(12 * u64{bps_}));
        if (auto r = read_at(0, region); !r.ok()) {
            return r.error();
        }
        u8* b = region.data();
        put_le64(b + 72, sectors_);
        put_le32(b + 84, fat_sectors_);
        put_le32(b + 88, heap_);
        put_le32(b + 92, clusters_);
        put_le32(b + 96, root_);
        b[112] = static_cast<u8>(used_.count_before(clusters_) * 100 / std::max<u64>(clusters_, 1));
        const u32 sum =
            exfat_boot_checksum(std::span<const u8>(region.data(), static_cast<usize>(11 * u64{bps_})), bps_);
        for (u32 i = 0; i < bps_ / 4; ++i) {
            put_le32(b + 11 * u64{bps_} + 4 * u64{i}, sum);
        }
        if (auto w = write_at(12 * u64{bps_}, region); !w.ok()) {
            return w.error();
        }
        return write_at(0, region);
    }

    std::vector<u8> boot_;
    u32 bps_{0};
    u32 spc_{0};
    u64 sectors_{0};
    u32 fat_offset_{0};
    u32 fat_sectors_{0};
    u32 heap_{0};
    u32 clusters_{0};
    u32 root_{0};
    u8 fats_{1};
    std::vector<u32> next_;
    std::vector<Folder> folders_;
    std::vector<Stream> streams_;
    std::optional<usize> bitmap_;
};

}  // namespace

/// Makes the resizer when the boot sector is an exFAT boot sector with sane fields.
std::unique_ptr<ClusterResizer> make_exfat_resizer(RawDrive& drive, u64 offset, u64 bytes, std::span<const u8> boot) {
    auto r = std::make_unique<ExfatResizer>(drive, offset, bytes, boot);
    if (!r->accepts(drive.sector_size())) {
        return nullptr;
    }
    return r;
}

}  // namespace dc::fs::detail
