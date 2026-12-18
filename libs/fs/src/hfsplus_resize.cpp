// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

/// @file
/// The grow and the shrink of an HFS+ or HFSX volume (Apple TN1150). A grow makes the allocation file larger when
/// its bits do not cover the new blocks. A shrink moves the used blocks after the new end to free blocks before it,
/// and changes each extent that points to them: the five special files of the volume header, the extents overflow
/// file, the forks of the catalog file records and the fork records of the attributes file. Both write the volume
/// header and its copy (the alternate volume header) 1024 bytes before the new end.

#include "le_bytes.hpp"
#include "volume_resize_internal.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <map>
#include <tuple>

namespace dc::fs::detail {
namespace {

using detail::be16;
using detail::be32;
using detail::be64;
using detail::le32;
using detail::le64;
using detail::put_be32;
using detail::put_be64;

/// The byte offset of the volume header, and the bytes before the end of the alternate volume header.
constexpr u64 kHeaderAt = 1024;
/// The bytes of a volume header.
constexpr usize kHeaderBytes = 512;

/// The offsets of the fields of the volume header (HFSPlusVolumeHeader).
namespace vh {
constexpr usize signature = 0;
constexpr usize version = 2;
constexpr usize attributes = 4;
constexpr usize journal_info = 12;
constexpr usize block_size = 40;
constexpr usize total_blocks = 44;
constexpr usize free_blocks = 48;
constexpr usize next_allocation = 52;
constexpr usize forks = 112;  ///< Allocation, extents, catalog, attributes and startup file, 80 bytes each.
}  // namespace vh

constexpr u16 kHfsPlus = 0x482B;            ///< "H+"
constexpr u16 kHfsx = 0x4858;               ///< "HX"
constexpr u32 kUnmounted = 1U << 8U;        ///< kHFSVolumeUnmountedBit: the volume was unmounted cleanly.
constexpr u32 kInconsistent = 1U << 11U;    ///< kHFSVolumeInconsistentBit: the volume needs a repair.
constexpr u32 kJournaled = 1U << 13U;       ///< kHFSVolumeJournaledBit.
constexpr u32 kJournalInFs = 1;             ///< kJIJournalInFSMask of the journal info block.
constexpr u32 kJournalMagic = 0x4A4E4C78;   ///< "JNLx", the magic of the journal header.
constexpr u32 kJournalEndian = 0x12345678;  ///< The endian mark of the journal header.
constexpr u64 kShrinkMargin = 64;           ///< Free blocks that the smallest size keeps.

/// The file IDs of the special files, in the order of the forks of the volume header.
constexpr std::array<u32, 5> kSpecialIds{6, 3, 4, 8, 7};
constexpr usize kAllocation = 0;   ///< The index of the allocation file in the volume header.
constexpr usize kExtentsFile = 1;  ///< The index of the extents overflow file.
constexpr usize kCatalog = 2;      ///< The index of the catalog file.
constexpr usize kAttributes = 3;   ///< The index of the attributes file.

/// The catalog record type of a file, and the offsets of its forks in the record.
constexpr u16 kFileRecord = 2;
constexpr usize kDataFork = 88;
constexpr usize kResourceFork = 168;
/// The attributes record types with extents: a fork (HFSPlusAttrForkData) and more extents (HFSPlusAttrExtents).
constexpr u32 kAttrFork = 0x20;
constexpr u32 kAttrExtents = 0x30;

/// One extent: the first allocation block and the block count.
struct Extent {
    u32 start{0};  ///< The first block.
    u32 count{0};  ///< The blocks.
};

/// Reads the eight extents of an extent record (HFSPlusExtentRecord). The empty ones at the end are left out.
std::vector<Extent> read_extents(const u8* p) {
    std::vector<Extent> out;
    for (usize i = 0; i < 8; ++i) {
        const Extent e{be32(p + 8 * i), be32(p + 8 * i + 4)};
        if (e.count == 0) {
            break;
        }
        out.push_back(e);
    }
    return out;
}

/// Writes up to eight extents into an extent record; the rest of the record becomes zero.
void write_extents(u8* p, const std::vector<Extent>& list) {
    std::memset(p, 0, 64);
    for (usize i = 0; i < list.size(); ++i) {
        put_be32(p + 8 * i, list[i].start);
        put_be32(p + 8 * i + 4, list[i].count);
    }
}

/// A B-tree file in memory (catalog, extents overflow or attributes): the bytes and the facts of the header node.
struct Tree {
    std::vector<u8> bytes;    ///< The whole file.
    std::vector<Extent> map;  ///< The extents of the file.
    u32 node_size{0};         ///< The bytes of a node.
    u32 first_leaf{0};        ///< The first leaf node.
};

/// Calls a function with the data of each record of the leaf nodes of a tree, in key order. It gives false when
/// the chain of leaf nodes is damaged.
template <typename F>
bool for_each_leaf_record(Tree& tree, F&& f) {
    const usize total = tree.node_size == 0 ? 0 : tree.bytes.size() / tree.node_size;
    u32 node = tree.first_leaf;
    usize seen = 0;
    while (node != 0) {
        if (node >= total || ++seen > total) {
            return false;
        }
        u8* n = &tree.bytes[usize{node} * tree.node_size];
        if (static_cast<s8>(n[8]) != -1) {
            return false;
        }
        const u16 records = be16(n + 10);
        for (u16 r = 0; r < records; ++r) {
            const usize at = be16(n + tree.node_size - 2 * (usize{r} + 1));
            const usize next = be16(n + tree.node_size - 2 * (usize{r} + 2));
            if (at + 2 > next || next > tree.node_size - 2 * (usize{records} + 1)) {
                return false;
            }
            usize data = at + 2 + be16(n + at);
            data += data % 2;
            if (data > next) {
                return false;
            }
            f(n + at, n + data, next - data);
        }
        node = be32(n);
    }
    return true;
}

/// An HFS+ or HFSX volume that is not in an HFS wrapper. The volume must be clean: unmounted, not inconsistent, and
/// with an empty journal. A shrink does not move the journal or its info block.
class HfsPlusResizer final : public ClusterResizer {
public:
    /// Keeps the drive and the place of the volume.
    HfsPlusResizer(RawDrive& drive, u64 offset, u64 bytes) noexcept : ClusterResizer(drive, offset, bytes) {}

    /// Reads the volume header, the allocation file, the B-tree files and the journal header.
    Result<void> load() override {
        header_.resize(kHeaderBytes);
        if (auto r = read_bytes(kHeaderAt, header_); !r.ok()) {
            return r;
        }
        const u16 sig = be16(&header_[vh::signature]);
        bs_ = be32(&header_[vh::block_size]);
        total_ = be32(&header_[vh::total_blocks]);
        if ((sig != kHfsPlus && sig != kHfsx) || bs_ < 512 || (bs_ & (bs_ - 1)) != 0 || total_ < 8 ||
            u64{total_} * bs_ > bytes_) {
            return fail(ErrorCode::parse, "The HFS+ volume header is not valid");
        }
        hfsx_ = sig == kHfsx;
        if (bs_ % drive_.sector_size() != 0) {
            return fail(ErrorCode::unsupported, "The HFS+ allocation block is smaller than a sector of the drive");
        }
        const u32 attributes = be32(&header_[vh::attributes]);
        if ((attributes & kUnmounted) == 0 || (attributes & kInconsistent) != 0) {
            return fail(ErrorCode::unsupported,
                        "The HFS+ volume was not unmounted cleanly: run a disk check (fsck_hfs) first");
        }
        cluster_bytes_ = bs_;
        // The extents overflow file has all its extents in the volume header; the other files can have more.
        extents_.map = fork_extents(kExtentsFile);
        if (auto r = load_tree(extents_); !r.ok()) {
            return r;
        }
        if (!for_each_leaf_record(extents_, [&](u8* key, u8* data, usize size) {
                if (be16(key) >= 10 && size >= 64) {
                    overflow_[{be32(key + 4), key[2], be32(key + 8)}] = data;
                }
            })) {
            return fail(ErrorCode::parse, "The HFS+ extents overflow file is damaged");
        }
        catalog_.map = file_extents(kCatalog);
        if (auto r = load_tree(catalog_); !r.ok()) {
            return r;
        }
        attributes_.map = file_extents(kAttributes);
        if (auto r = load_tree(attributes_); !r.ok()) {
            return r;
        }
        auto bitmap_map = file_extents(kAllocation);
        if (auto r = read_file(bitmap_map, bitmap_); !r.ok()) {
            return r;
        }
        if (bitmap_.size() * 8 < total_) {
            return fail(ErrorCode::parse, "The HFS+ allocation file is too small");
        }
        used_ = ClusterMap(total_);
        for (u32 b = 0; b < total_; ++b) {
            if ((bitmap_[b / 8] & (0x80U >> (b % 8))) != 0) {
                used_.set(b, true);
            }
        }
        if ((attributes & kJournaled) != 0) {
            return check_journal();
        }
        return {};
    }

    /// Gives the used blocks (and the journal, which does not move) plus a margin as the smallest size, and 2^32 - 1
    /// blocks as the largest.
    [[nodiscard]] ResizeLimits limits() const override {
        ResizeLimits l;
        l.file_system = hfsx_ ? "HFSX" : "HFS+";
        l.bytes = u64{total_} * bs_;
        l.cluster_bytes = bs_;
        const u64 used = used_.count_before(total_);
        l.used_bytes = used * bs_;
        const u64 min_blocks = std::min<u64>(total_, std::max(used + kShrinkMargin, fixed_end_ + 1));
        l.min_bytes = min_blocks * bs_;
        l.max_bytes = u64{0xFFFFFFFF} * bs_;
        return l;
    }

protected:
    /// Grows or shrinks the volume to the blocks of new_bytes.
    Result<void> apply(u64 new_bytes) override {
        const u64 blocks = new_bytes / bs_;
        if (blocks == total_ && new_bytes == bytes_) {
            return {};
        }
        // The last block holds the alternate volume header when the volume ends at a block edge.
        if (u64{total_} * bs_ + kHeaderAt > bytes_) {
            used_.set(total_ - 1, false);
        }
        if (blocks < total_) {
            if (auto r = shrink(static_cast<u32>(blocks)); !r.ok()) {
                return r;
            }
        } else {
            used_.resize(blocks);
            if (auto r = grow_bitmap(static_cast<u32>(blocks)); !r.ok()) {
                return r;
            }
        }
        used_.set(blocks - 1, true);
        total_ = static_cast<u32>(blocks);
        return finish(new_bytes);
    }

    /// Gives the blocks of the volume.
    [[nodiscard]] u64 cluster_count() const noexcept override { return total_; }
    /// Gives the byte offset of a block.
    [[nodiscard]] u64 cluster_offset(u64 index) const noexcept override { return index * bs_; }

private:
    /// Reads bytes at any offset, through whole sectors.
    Result<void> read_bytes(u64 at, std::span<u8> out) {
        const u32 sector = drive_.sector_size();
        const u64 first = at / sector * sector;
        std::vector<u8> buffer(static_cast<usize>((at + out.size() + sector - 1) / sector * sector - first));
        if (auto r = read_at(first, buffer); !r.ok()) {
            return r;
        }
        std::copy_n(buffer.begin() + static_cast<std::ptrdiff_t>(at - first), out.size(), out.begin());
        return {};
    }

    /// Gives the eight extents of a fork of the volume header.
    [[nodiscard]] std::vector<Extent> fork_extents(usize fork) const {
        return read_extents(&header_[vh::forks + 80 * fork + 16]);
    }

    /// Gives the extents of a special file: the volume header, then its records in the extents overflow file.
    [[nodiscard]] std::vector<Extent> file_extents(usize fork) const {
        auto out = fork_extents(fork);
        for (auto it = overflow_.lower_bound({kSpecialIds[fork], 0, 0});
             it != overflow_.end() && std::get<0>(it->first) == kSpecialIds[fork] && std::get<1>(it->first) == 0;
             ++it) {
            const auto more = read_extents(it->second);
            out.insert(out.end(), more.begin(), more.end());
        }
        return out;
    }

    /// Reads the blocks of a list of extents into one buffer.
    Result<void> read_file(const std::vector<Extent>& map, std::vector<u8>& out) {
        u64 blocks = 0;
        for (const auto& e : map) {
            if (u64{e.start} + e.count > total_) {
                return fail(ErrorCode::parse, "An HFS+ extent is outside the volume");
            }
            blocks += e.count;
        }
        out.assign(static_cast<usize>(blocks * bs_), 0);
        usize at = 0;
        for (const auto& e : map) {
            const usize n = usize{e.count} * bs_;
            if (auto r = read_at(u64{e.start} * bs_, std::span<u8>(out).subspan(at, n)); !r.ok()) {
                return r;
            }
            at += n;
        }
        return {};
    }

    /// Writes one buffer to the blocks of a list of extents.
    Result<void> write_file(const std::vector<Extent>& map, std::span<const u8> data) {
        usize at = 0;
        for (const auto& e : map) {
            const usize n = std::min<usize>(usize{e.count} * bs_, data.size() - at);
            if (auto r = write_at(u64{e.start} * bs_, data.subspan(at, n)); !r.ok()) {
                return r;
            }
            at += n;
        }
        return {};
    }

    /// Reads a B-tree file and the node size and first leaf of its header node. An empty file is an absent tree.
    Result<void> load_tree(Tree& tree) {
        if (auto r = read_file(tree.map, tree.bytes); !r.ok()) {
            return r;
        }
        if (tree.bytes.empty()) {
            return {};
        }
        if (tree.bytes.size() < 14 + 106 || tree.bytes[8] != 1) {
            return fail(ErrorCode::parse, "An HFS+ B-tree has no header node");
        }
        tree.first_leaf = be32(&tree.bytes[14 + 10]);
        tree.node_size = be16(&tree.bytes[14 + 18]);
        if (tree.node_size < 512 || tree.bytes.size() % tree.node_size != 0) {
            return fail(ErrorCode::parse, "An HFS+ B-tree has a bad node size");
        }
        return {};
    }

    /// Checks that the journal has no transactions (its start is its end), and keeps the end of the journal and of
    /// its info block, which a shrink does not move.
    Result<void> check_journal() {
        const u32 info = be32(&header_[vh::journal_info]);
        if (info == 0 || info >= total_) {
            return fail(ErrorCode::parse, "The HFS+ journal info block is not valid");
        }
        std::vector<u8> jib(bs_);
        if (auto r = read_at(u64{info} * bs_, jib); !r.ok()) {
            return r;
        }
        fixed_end_ = info + 1;
        if ((be32(jib.data()) & kJournalInFs) == 0) {
            return fail(ErrorCode::unsupported, "The HFS+ journal is on another device");
        }
        const u64 at = be64(&jib[36]);
        const u64 size = be64(&jib[44]);
        if (at % bs_ != 0 || at + size > u64{total_} * bs_) {
            return fail(ErrorCode::parse, "The place of the HFS+ journal is not valid");
        }
        fixed_end_ = std::max<u64>(fixed_end_, (at + size + bs_ - 1) / bs_);
        std::array<u8, 24> head{};
        if (auto r = read_bytes(at, head); !r.ok()) {
            return r;
        }
        const bool little = le32(head.data()) == kJournalMagic && le32(&head[4]) == kJournalEndian;
        const bool big = be32(head.data()) == kJournalMagic && be32(&head[4]) == kJournalEndian;
        if (!little && !big) {
            return {};  // No journal header yet: nothing to replay.
        }
        const u64 start = little ? le64(&head[8]) : be64(&head[8]);
        const u64 end = little ? le64(&head[16]) : be64(&head[16]);
        if (start != end) {
            return fail(ErrorCode::unsupported,
                        "The HFS+ journal has transactions: mount and unmount the volume on a Mac first");
        }
        return {};
    }

    /// Gives the extents of a list after the moves, with the runs that touch joined. It fails when the list needs
    /// more than eight extents.
    [[nodiscard]] Result<std::vector<Extent>> remapped(const std::vector<Extent>& list, const ClusterRemap& remap) {
        std::vector<Extent> out;
        for (const auto& e : list) {
            for (const auto& p : remap.pieces(e.start, e.count)) {
                if (!out.empty() && u64{out.back().start} + out.back().count == p.to) {
                    out.back().count += static_cast<u32>(p.count);
                } else {
                    out.push_back({static_cast<u32>(p.to), static_cast<u32>(p.count)});
                }
            }
        }
        if (out.size() > 8) {
            return fail(ErrorCode::unsupported,
                        "The HFS+ volume is too fragmented for this size: a fork needs more than eight extents");
        }
        return out;
    }

    /// Plans the moves of the blocks after the new end, changes each extent record in memory and copies the blocks.
    /// The B-tree files, the allocation file and the volume header are written in finish().
    Result<void> shrink(u32 blocks) {
        if (fixed_end_ > blocks - 1) {
            return fail(ErrorCode::unsupported, "The HFS+ journal is after the new end of the volume");
        }
        auto plan = plan_moves(blocks - 1);
        if (!plan.ok()) {
            return plan.error();
        }
        const ClusterRemap& remap = plan.value();
        used_.resize(blocks);
        // Change every extent record in memory first: an error leaves the volume as it was.
        std::vector<std::pair<u8*, std::vector<Extent>>> changes;
        const auto change = [&](u8* record) -> Result<void> {
            auto list = remapped(read_extents(record), remap);
            if (!list.ok()) {
                return list.error();
            }
            changes.emplace_back(record, std::move(list.value()));
            return {};
        };
        for (usize f = 0; f < kSpecialIds.size(); ++f) {
            if (auto r = change(&header_[vh::forks + 80 * f + 16]); !r.ok()) {
                return r;
            }
        }
        for (auto& [key, data] : overflow_) {
            if (auto r = change(data); !r.ok()) {
                return r;
            }
        }
        Result<void> failed{};
        const bool catalog_ok = for_each_leaf_record(catalog_, [&](u8*, u8* data, usize size) {
            if (failed.ok() && size >= kResourceFork + 80 && be16(data) == kFileRecord) {
                failed = change(data + kDataFork + 16);
                if (failed.ok()) {
                    failed = change(data + kResourceFork + 16);
                }
            }
        });
        const bool attributes_ok =
            attributes_.bytes.empty() || for_each_leaf_record(attributes_, [&](u8*, u8* data, usize size) {
                const u32 type = size >= 4 ? be32(data) : 0;
                if (failed.ok() && type == kAttrFork && size >= 8 + 80) {
                    failed = change(data + 8 + 16);
                } else if (failed.ok() && type == kAttrExtents && size >= 8 + 64) {
                    failed = change(data + 8);
                }
            });
        if (!catalog_ok || !attributes_ok) {
            return fail(ErrorCode::parse, "An HFS+ B-tree is damaged");
        }
        if (!failed.ok()) {
            return failed;
        }
        if (auto r = copy_moves(remap, 0.0, 0.8); !r.ok()) {
            return r;
        }
        for (auto& [record, list] : changes) {
            write_extents(record, list);
        }
        moved_bytes_ = remap.moved() * bs_;
        extents_.map = fork_extents(kExtentsFile);
        catalog_.map = file_extents(kCatalog);
        attributes_.map = file_extents(kAttributes);
        return {};
    }

    /// Makes the allocation file large enough for the bits of the new blocks: its last extent grows when the blocks
    /// after it are free, or a new extent takes the first free run.
    Result<void> grow_bitmap(u32 blocks) {
        u8* fork = &header_[vh::forks + 80 * kAllocation];
        auto list = read_extents(fork + 16);
        u64 have = 0;
        for (const auto& e : list) {
            have += e.count;
        }
        const u64 need = (u64{blocks} + u64{bs_} * 8 - 1) / (u64{bs_} * 8);
        if (need > have) {
            const auto more_records = overflow_.lower_bound({kSpecialIds[kAllocation], 0, 0});
            if (more_records != overflow_.end() && std::get<0>(more_records->first) == kSpecialIds[kAllocation]) {
                return fail(ErrorCode::unsupported, "The HFS+ allocation file has overflow extents");
            }
            u64 more = need - have;
            Extent& last = list.back();
            while (more > 0 && u64{last.start} + last.count < blocks - 1 && !used_.used(last.start + last.count)) {
                used_.set(last.start + last.count, true);
                ++last.count;
                --more;
            }
            if (more > 0) {
                // The new blocks after the old end are free: the new extent goes there.
                const u64 from = used_.next_free(total_ - 1, blocks - 1);
                u64 run = from;
                while (run < from + more && run < blocks - 1 && !used_.used(run)) {
                    ++run;
                }
                if (run - from < more || list.size() >= 8) {
                    return fail(ErrorCode::unsupported, "No free run for the larger HFS+ allocation file");
                }
                for (u64 b = from; b < run; ++b) {
                    used_.set(b, true);
                }
                list.push_back({static_cast<u32>(from), static_cast<u32>(more)});
            }
            write_extents(fork + 16, list);
            put_be32(fork + 12, static_cast<u32>(need));
            put_be64(fork, need * bs_);
        }
        return {};
    }

    /// Writes the B-tree files (after a shrink), the allocation file, the volume header and the alternate volume
    /// header at the new end. The old alternate volume header becomes zero.
    Result<void> finish(u64 new_bytes) {
        if (moved_bytes_ > 0) {
            for (Tree* tree : {&extents_, &catalog_, &attributes_}) {
                if (auto r = write_file(tree->map, tree->bytes); !r.ok()) {
                    return r;
                }
            }
        }
        const auto map = file_extents(kAllocation);
        u64 bitmap_bytes = 0;
        for (const auto& e : map) {
            bitmap_bytes += u64{e.count} * bs_;
        }
        bitmap_.assign(static_cast<usize>(bitmap_bytes), 0);
        u64 used = 0;
        for (u32 b = 0; b < total_; ++b) {
            if (used_.used(b)) {
                bitmap_[b / 8] = static_cast<u8>(bitmap_[b / 8] | (0x80U >> (b % 8)));
                ++used;
            }
        }
        if (auto r = write_file(map, bitmap_); !r.ok()) {
            return r;
        }
        put_be32(&header_[vh::total_blocks], total_);
        put_be32(&header_[vh::free_blocks], static_cast<u32>(total_ - used));
        if (be32(&header_[vh::next_allocation]) >= total_) {
            put_be32(&header_[vh::next_allocation], 0);
        }
        report(0.9);
        if (new_bytes > bytes_) {
            const std::vector<u8> zero(kHeaderBytes, 0);
            if (auto r = patch_at(bytes_ - kHeaderAt, zero); !r.ok()) {
                return r;
            }
        }
        if (auto r = patch_at(new_bytes - kHeaderAt, header_); !r.ok()) {
            return r;
        }
        return patch_at(kHeaderAt, header_);
    }

    u32 bs_{0};
    u32 total_{0};
    bool hfsx_{false};
    u64 fixed_end_{0};
    std::vector<u8> header_;
    std::vector<u8> bitmap_;
    Tree extents_;
    Tree catalog_;
    Tree attributes_;
    /// The records of the extents overflow file by file ID, fork type and first file block: the record data in
    /// extents_.bytes.
    std::map<std::tuple<u32, u8, u32>, u8*> overflow_;
};

}  // namespace

/// Finds "H+" or "HX" with version 4 or 5 at byte 1024.
std::unique_ptr<ClusterResizer> make_hfsplus_resizer(RawDrive& drive, u64 offset, u64 bytes, std::span<const u8> head) {
    if (head.size() < kHeaderAt + kHeaderBytes) {
        return nullptr;
    }
    const u8* h = &head[kHeaderAt];
    const u16 sig = be16(h + vh::signature);
    const u16 version = be16(h + vh::version);
    if ((sig == kHfsPlus && version == 4) || (sig == kHfsx && version == 5)) {
        return std::make_unique<HfsPlusResizer>(drive, offset, bytes);
    }
    return nullptr;
}

}  // namespace dc::fs::detail
