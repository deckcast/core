// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

/// @file
/// The resize of a FAT12, FAT16 or FAT32 volume (volume_resize.hpp), from the Microsoft "FAT32 File System
/// Specification" (version 1.03).

#include "le_bytes.hpp"
#include "volume_resize_internal.hpp"

#include <algorithm>
#include <cstring>
#include <set>

namespace dc::fs::detail {
namespace {

/// The FAT types, by the cluster count of the specification.
enum class FatKind : u8 { fat12, fat16, fat32 };

/// The most clusters of FAT12 and FAT16, and the most cluster number of FAT32.
constexpr u64 kMaxFat12 = 4084;
constexpr u64 kMaxFat16 = 65524;
constexpr u64 kMaxFat32 = 0x0FFFFFF5;

/// Gives the type of a cluster count.
FatKind kind_of(u64 clusters) noexcept {
    return clusters <= kMaxFat12 ? FatKind::fat12 : clusters <= kMaxFat16 ? FatKind::fat16 : FatKind::fat32;
}

/// The resize of one FAT volume.
class FatResizer final : public ClusterResizer {
public:
    /// Keeps the fields of the boot sector.
    FatResizer(RawDrive& drive, u64 offset, u64 bytes, std::span<const u8> boot)
        : ClusterResizer(drive, offset, bytes), boot_(boot.begin(), boot.end()) {}

    /// Checks the boot sector: the jump, the signature, the fields of the BPB and the cluster count.
    [[nodiscard]] bool accepts(u32 drive_sector) {
        const u8* b = boot_.data();
        if ((b[0] != 0xEB && b[0] != 0xE9) || b[510] != 0x55 || b[511] != 0xAA) {
            return false;
        }
        if (std::memcmp(b + 3, "NTFS    ", 8) == 0 || std::memcmp(b + 3, "EXFAT   ", 8) == 0) {
            return false;
        }
        bps_ = le16(b + 11);
        spc_ = b[13];
        reserved_ = le16(b + 14);
        fats_ = b[16];
        root_entries_ = le16(b + 17);
        const u32 total16 = le16(b + 19);
        fat_sectors_ = le16(b + 22) != 0 ? le16(b + 22) : le32(b + 36);
        sectors_ = total16 != 0 ? total16 : le32(b + 32);
        if (bps_ != drive_sector || spc_ == 0 || (spc_ & (spc_ - 1)) != 0 || reserved_ == 0 || fats_ == 0 ||
            fat_sectors_ == 0 || sectors_ == 0 || u64{sectors_} * bps_ > bytes_) {
            return false;
        }
        root_sectors_ = (u64{root_entries_} * 32 + bps_ - 1) / bps_;
        const u64 data = u64{reserved_} + u64{fats_} * fat_sectors_ + root_sectors_;
        if (data >= sectors_) {
            return false;
        }
        clusters_ = (sectors_ - data) / spc_;
        // A FAT32 volume has no 16-bit FAT size. Some small FAT32 volumes have fewer clusters than the type needs:
        // they keep their type, and the shrink keeps at least their cluster count.
        kind_ = le16(b + 22) == 0 ? FatKind::fat32 : kind_of(clusters_);
        if (kind_ == FatKind::fat32 && root_entries_ != 0) {
            return false;
        }
        low_ = kind_ == FatKind::fat12   ? 1
               : kind_ == FatKind::fat16 ? kMaxFat12 + 1
                                         : std::min<u64>(kMaxFat16 + 1, clusters_);
        cluster_bytes_ = u64{spc_} * bps_;
        return true;
    }

    /// Reads the first FAT and marks each cluster with an entry that is not 0.
    Result<void> load() override {
        std::vector<u8> fat(static_cast<usize>(u64{fat_sectors_} * bps_));
        if (auto r = read_at(u64{reserved_} * bps_, fat); !r.ok()) {
            return r.error();
        }
        if (fat_bytes_for(clusters_) > fat.size()) {
            return fail(ErrorCode::parse, "The FAT is too small for the clusters of the volume");
        }
        next_.resize(static_cast<usize>(clusters_ + 2));
        for (u64 c = 0; c < clusters_ + 2; ++c) {
            next_[static_cast<usize>(c)] = get_entry(fat, c);
        }
        used_ = ClusterMap(clusters_);
        for (u64 c = 2; c < clusters_ + 2; ++c) {
            if (value(next_[static_cast<usize>(c)]) != 0) {
                used_.set(c - 2, true);
            }
        }
        if (kind_ == FatKind::fat32) {
            root_cluster_ = le32(boot_.data() + 44);
            if (root_cluster_ < 2 || root_cluster_ >= clusters_ + 2) {
                return fail(ErrorCode::parse, "The FAT32 root cluster is outside the volume");
            }
        }
        return {};
    }

    /// The used clusters and the cluster range of the type give the sizes.
    ResizeLimits limits() const override {
        ResizeLimits l;
        l.file_system = kind_ == FatKind::fat12 ? "FAT12" : kind_ == FatKind::fat16 ? "FAT16" : "FAT32";
        l.bytes = u64{sectors_} * bps_;
        l.cluster_bytes = static_cast<u32>(cluster_bytes_);
        const u64 used = used_.count_before(used_.size());
        l.used_bytes = used * cluster_bytes_;
        const u64 high = max_clusters();
        l.min_bytes = (data_start(fat_sectors_) + std::max(low_, used) * spc_) * bps_;
        const u64 fat_high = std::max<u64>(fat_sectors_, (fat_bytes_for(high) + bps_ - 1) / bps_);
        l.max_bytes = std::min<u64>(data_start(fat_high) + high * spc_, 0xFFFFFFFFULL) * bps_;
        l.max_bytes = std::max(l.max_bytes, l.bytes);
        l.min_bytes = std::min(l.min_bytes, l.bytes);
        return l;
    }

protected:
    /// Moves the clusters after the new end (shrink) or the data area (a larger FAT), then writes the directories,
    /// the FATs, the boot sector and FSInfo.
    Result<void> apply(u64 new_bytes) override {
        const u64 sectors = new_bytes / bps_;
        auto [fat, clusters] = geometry(sectors);
        if (clusters < low_ || clusters > max_clusters() || (kind_ == FatKind::fat16 && fat > 0xFFFF)) {
            return fail(ErrorCode::invalid_argument, "The new size would change the FAT type");
        }
        std::vector<u32> table;
        if (clusters < clusters_) {
            for (u64 c = clusters; c < clusters_; ++c) {
                if (is_bad(next_[static_cast<usize>(c + 2)])) {
                    used_.set(c, false);  // A bad cluster after the new end goes with the end.
                }
            }
            auto remap = plan_moves(clusters);
            if (!remap.ok()) {
                return remap.error();
            }
            if (auto r = copy_moves(remap.value(), 0.0, 0.8); !r.ok()) {
                return r.error();
            }
            table = remapped_table(remap.value(), clusters);
            if (!remap.value().empty()) {
                if (auto r = fix_folders(remap.value(), table, clusters); !r.ok()) {
                    return r.error();
                }
                if (kind_ == FatKind::fat32) {
                    root_cluster_ = static_cast<u32>(remap.value().map(root_cluster_ - 2) + 2);
                }
            }
            used_.resize(clusters);
        } else {
            table = next_;
            table.resize(static_cast<usize>(clusters + 2), 0);
            used_.resize(clusters);
            if (fat > fat_sectors_) {
                const u64 delta = u64{fats_} * (fat - fat_sectors_) * bps_;
                const u64 root_from = (u64{reserved_} + u64{fats_} * fat_sectors_) * bps_;
                if (auto r = shift_clusters(delta, root_from, 0.0, 0.8); !r.ok()) {
                    return r.error();
                }
            }
        }
        fat_sectors_ = fat;
        clusters_ = clusters;
        sectors_ = static_cast<u32>(sectors);
        if (auto r = write_fats(table); !r.ok()) {
            return r.error();
        }
        report(0.9);
        return write_boot(clusters - used_.count_before(clusters));
    }

    /// The clusters after apply().
    u64 cluster_count() const noexcept override { return clusters_; }

    /// Cluster index 0 is cluster 2, at the start of the data area.
    u64 cluster_offset(u64 index) const noexcept override { return (data_start(fat_sectors_) + index * spc_) * bps_; }

private:
    /// Gives the first sector of the data area with a FAT of fat sectors.
    [[nodiscard]] u64 data_start(u64 fat) const noexcept { return u64{reserved_} + u64{fats_} * fat + root_sectors_; }

    /// Gives the bytes of a FAT with entries for clusters 0 to clusters + 1.
    [[nodiscard]] u64 fat_bytes_for(u64 clusters) const noexcept {
        const u64 entries = clusters + 2;
        return kind_ == FatKind::fat12 ? (entries * 3 + 1) / 2 : entries * (kind_ == FatKind::fat16 ? 2 : 4);
    }

    /// The most clusters of the type.
    [[nodiscard]] u64 max_clusters() const noexcept {
        return kind_ == FatKind::fat12 ? kMaxFat12 : kind_ == FatKind::fat16 ? kMaxFat16 : kMaxFat32 - 1;
    }

    /// Gives the FAT size and the cluster count for a volume of sectors: the FAT stays as it is, or becomes larger
    /// when the clusters do not fit in it. The clusters stop at the most of the type.
    [[nodiscard]] std::pair<u64, u64> geometry(u64 sectors) const noexcept {
        u64 fat = fat_sectors_;
        u64 clusters = 0;
        for (int i = 0; i < 8; ++i) {
            const u64 data = data_start(fat);
            clusters = sectors > data ? std::min((sectors - data) / spc_, max_clusters()) : 0;
            const u64 need = (fat_bytes_for(clusters) + bps_ - 1) / bps_;
            if (need <= fat) {
                break;
            }
            fat = need;
        }
        return {fat, clusters};
    }

    /// Gives the value of an entry without the 4 reserved bits of FAT32.
    [[nodiscard]] u32 value(u32 entry) const noexcept { return kind_ == FatKind::fat32 ? entry & 0x0FFFFFFFU : entry; }

    /// Tells if an entry marks a bad cluster.
    [[nodiscard]] bool is_bad(u32 entry) const noexcept {
        const u32 v = value(entry);
        return kind_ == FatKind::fat12 ? v == 0xFF7 : kind_ == FatKind::fat16 ? v == 0xFFF7 : v == 0x0FFFFFF7;
    }

    /// Tells if an entry points to another cluster of a volume of clusters.
    [[nodiscard]] static bool points(u32 v, u64 clusters) noexcept { return v >= 2 && v < clusters + 2; }

    /// Reads entry c of a FAT.
    [[nodiscard]] u32 get_entry(const std::vector<u8>& fat, u64 c) const noexcept {
        switch (kind_) {
            case FatKind::fat12: {
                const u16 pair = le16(fat.data() + c * 3 / 2);
                return (c & 1U) != 0 ? pair >> 4U : pair & 0x0FFFU;
            }
            case FatKind::fat16: return le16(fat.data() + c * 2);
            case FatKind::fat32: return le32(fat.data() + c * 4);
        }
        return 0;
    }

    /// Writes entry c of a FAT.
    void put_entry(std::vector<u8>& fat, u64 c, u32 v) const noexcept {
        switch (kind_) {
            case FatKind::fat12: {
                u8* p = fat.data() + c * 3 / 2;
                u16 pair = le16(p);
                pair = (c & 1U) != 0 ? static_cast<u16>((pair & 0x000FU) | (v << 4U))
                                     : static_cast<u16>((pair & 0xF000U) | (v & 0x0FFFU));
                put_le16(p, pair);
                break;
            }
            case FatKind::fat16: put_le16(fat.data() + c * 2, static_cast<u16>(v)); break;
            case FatKind::fat32: put_le32(fat.data() + c * 4, v); break;
        }
    }

    /// Makes the FAT of a shrink: each entry goes to the new place of its cluster, and each pointer to a moved
    /// cluster gets its new number. Bad clusters after the end go.
    [[nodiscard]] std::vector<u32> remapped_table(const ClusterRemap& remap, u64 clusters) const {
        std::vector<u32> table(static_cast<usize>(clusters + 2), 0);
        table[0] = next_[0];
        table[1] = next_[1];
        for (u64 c = 2; c < clusters_ + 2; ++c) {
            const u32 entry = next_[static_cast<usize>(c)];
            const u32 v = value(entry);
            if (v == 0 || (is_bad(entry) && c - 2 >= clusters)) {
                continue;
            }
            const u64 to = remap.map(c - 2) + 2;
            u32 out = entry;
            if (points(v, clusters_)) {
                out = (entry & ~0x0FFFFFFFU) | static_cast<u32>(remap.map(v - 2) + 2);
            }
            table[static_cast<usize>(to)] = out;
        }
        return table;
    }

    /// Gives the clusters of a chain in a FAT, at most the cluster count.
    [[nodiscard]] std::vector<u64> chain(const std::vector<u32>& table, u64 first, u64 clusters) const {
        std::vector<u64> out;
        u64 c = first;
        while (points(static_cast<u32>(c), clusters) && out.size() < clusters) {
            out.push_back(c);
            c = value(table[static_cast<usize>(c)]);
        }
        return out;
    }

    /// Changes the first cluster of each directory entry that points to a moved cluster, in the root folder and in
    /// each folder below it. The folders are read at their new places (the data is already there).
    Result<void> fix_folders(const ClusterRemap& remap, const std::vector<u32>& table, u64 clusters) {
        std::vector<u64> todo;
        std::set<u64> seen;
        /// Changes the entries of one folder, and adds its subfolders to the list. It gives true on a change.
        const auto fix = [&](std::vector<u8>& bytes) {
            bool changed = false;
            for (usize at = 0; at + 32 <= bytes.size(); at += 32) {
                u8* e = bytes.data() + at;
                if (e[0] == 0) {
                    break;
                }
                if (e[0] == 0xE5 || e[11] == 0x0F || (e[11] & 0x08U) != 0) {
                    continue;
                }
                const u32 first = le16(e + 26) | (kind_ == FatKind::fat32 ? u32{le16(e + 20)} << 16U : 0U);
                if (!points(first, clusters_)) {
                    continue;
                }
                const u64 now = remap.map(first - 2) + 2;
                if (now != first) {
                    put_le16(e + 26, static_cast<u16>(now));
                    if (kind_ == FatKind::fat32) {
                        put_le16(e + 20, static_cast<u16>(now >> 16U));
                    }
                    changed = true;
                }
                const bool dot = e[0] == '.' && (e[1] == ' ' || (e[1] == '.' && e[2] == ' '));
                if ((e[11] & 0x10U) != 0 && !dot) {
                    todo.push_back(now);
                }
            }
            return changed;
        };
        if (kind_ == FatKind::fat32) {
            todo.push_back(remap.map(root_cluster_ - 2) + 2);
        } else {
            std::vector<u8> root(static_cast<usize>(root_sectors_ * bps_));
            const u64 at = (u64{reserved_} + u64{fats_} * fat_sectors_) * bps_;
            if (auto r = read_at(at, root); !r.ok()) {
                return r.error();
            }
            if (fix(root)) {
                if (auto w = write_at(at, root); !w.ok()) {
                    return w.error();
                }
            }
        }
        std::vector<u8> bytes;
        while (!todo.empty()) {
            const u64 first = todo.back();
            todo.pop_back();
            if (!seen.insert(first).second) {
                continue;
            }
            const auto list = chain(table, first, clusters);
            bytes.assign(static_cast<usize>(list.size() * cluster_bytes_), 0);
            for (usize i = 0; i < list.size(); ++i) {
                auto part = std::span<u8>(bytes).subspan(static_cast<usize>(i * cluster_bytes_),
                                                         static_cast<usize>(cluster_bytes_));
                if (auto r = read_at(cluster_offset(list[i] - 2), part); !r.ok()) {
                    return r.error();
                }
            }
            if (!fix(bytes)) {
                continue;
            }
            for (usize i = 0; i < list.size(); ++i) {
                auto part = std::span<const u8>(bytes).subspan(static_cast<usize>(i * cluster_bytes_),
                                                               static_cast<usize>(cluster_bytes_));
                if (auto w = write_at(cluster_offset(list[i] - 2), part); !w.ok()) {
                    return w.error();
                }
            }
        }
        return {};
    }

    /// Writes each copy of the FAT with the entries of the table and zeros after them.
    Result<void> write_fats(const std::vector<u32>& table) {
        std::vector<u8> fat(static_cast<usize>(u64{fat_sectors_} * bps_), 0);
        for (u64 c = 0; c < table.size(); ++c) {
            put_entry(fat, c, table[static_cast<usize>(c)]);
        }
        for (u32 i = 0; i < fats_; ++i) {
            if (auto w = write_at((u64{reserved_} + u64{i} * fat_sectors_) * bps_, fat); !w.ok()) {
                return w.error();
            }
        }
        return {};
    }

    /// Writes the sectors, the FAT size and the root cluster to the boot sector (and to the FAT32 backup), and the
    /// free count to FSInfo and its backup.
    Result<void> write_boot(u64 free) {
        u8* b = boot_.data();
        if (kind_ != FatKind::fat32 && sectors_ <= 0xFFFF) {
            put_le16(b + 19, static_cast<u16>(sectors_));
            put_le32(b + 32, 0);
        } else {
            put_le16(b + 19, 0);
            put_le32(b + 32, sectors_);
        }
        if (kind_ == FatKind::fat32) {
            put_le32(b + 36, static_cast<u32>(fat_sectors_));
            put_le32(b + 44, root_cluster_);
        } else {
            put_le16(b + 22, static_cast<u16>(fat_sectors_));
        }
        std::vector<u8> sector(bps_);
        std::copy_n(boot_.begin(), std::min<usize>(boot_.size(), bps_), sector.begin());
        if (auto w = write_at(0, sector); !w.ok()) {
            return w.error();
        }
        if (kind_ != FatKind::fat32) {
            return {};
        }
        const u32 backup = le16(b + 50);
        const u32 fsinfo = le16(b + 48);
        if (backup != 0 && backup != 0xFFFF && backup < reserved_) {
            if (auto w = write_at(u64{backup} * bps_, sector); !w.ok()) {
                return w.error();
            }
        }
        for (const u32 at : {fsinfo, backup != 0 && backup != 0xFFFF ? backup + 1 : 0U}) {
            if (at == 0 || at == 0xFFFF || at >= reserved_) {
                continue;
            }
            if (auto r = read_at(u64{at} * bps_, sector); !r.ok()) {
                return r.error();
            }
            if (le32(sector.data()) != 0x41615252U || le32(sector.data() + 484) != 0x61417272U) {
                continue;
            }
            put_le32(sector.data() + 488, static_cast<u32>(free));
            put_le32(sector.data() + 492, 0xFFFFFFFFU);
            if (auto w = write_at(u64{at} * bps_, sector); !w.ok()) {
                return w.error();
            }
        }
        return {};
    }

    std::vector<u8> boot_;
    u32 bps_{0};
    u32 spc_{0};
    u32 reserved_{0};
    u32 fats_{0};
    u32 root_entries_{0};
    u64 root_sectors_{0};
    u64 fat_sectors_{0};
    u32 sectors_{0};
    u64 clusters_{0};
    FatKind kind_{FatKind::fat32};
    u64 low_{1};
    u32 root_cluster_{0};
    std::vector<u32> next_;
};

}  // namespace

/// Makes the resizer when the boot sector is a FAT boot sector with sane fields.
std::unique_ptr<ClusterResizer> make_fat_resizer(RawDrive& drive, u64 offset, u64 bytes, std::span<const u8> boot) {
    auto r = std::make_unique<FatResizer>(drive, offset, bytes, boot);
    if (!r->accepts(drive.sector_size())) {
        return nullptr;
    }
    return r;
}

}  // namespace dc::fs::detail
