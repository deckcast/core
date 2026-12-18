// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "ext_meta.hpp"
#include "le_bytes.hpp"
#include "volume_resize_internal.hpp"

#include <algorithm>
#include <cstring>
#include <map>
#include <unordered_map>

namespace dc::fs::detail {
namespace {

using detail::le16;
using detail::le32;
using detail::put_le16;
using detail::put_le32;
namespace sb = ext::sb;
namespace gd = ext::gd;
namespace ino = ext::ino;
namespace feature = ext::feature;

/// The inode of the bad blocks list, of the resize inode and of the journal.
constexpr u32 kBadBlocksInode = 1;
constexpr u32 kResizeInode = 7;
constexpr u32 kJournalInode = 8;
/// The fewest free blocks that the last group keeps after its structures, as resize2fs asks.
constexpr u64 kLastGroupSlack = 50;
/// The blocks that a shrink keeps free for new extent leaves and for the margin.
constexpr u64 kShrinkMargin = 64;
/// The file types of the mode that have blocks.
constexpr u16 kTypeMask = 0xF000;
constexpr u16 kTypeDir = 0x4000;
constexpr u16 kTypeFile = 0x8000;
constexpr u16 kTypeLink = 0xA000;

/// Tells if a value is a power of a base (1 counts).
bool power_of(u64 value, u64 base) noexcept {
    while (value > 1 && value % base == 0) {
        value /= base;
    }
    return value == 1;
}

/// A run of data blocks of a file: logical blocks from logical, at blocks from (before) and to (after the resize).
struct DataRun {
    u64 logical{0};  ///< The first block of the file.
    u64 from{0};     ///< The first block of the volume before.
    u64 to{0};       ///< The first block of the volume after.
    u64 count{0};    ///< The blocks.
};

/// An inode that the shrink changes: its blocks move, or it moves to another number.
struct InodeWork {
    u32 number{0};              ///< The inode number before.
    u32 new_number{0};          ///< The inode number after.
    std::vector<u8> raw;        ///< The inode.
    std::vector<DataRun> runs;  ///< The data blocks of a directory or of the orphan file.
    bool directory{false};      ///< It is a directory.
    bool needed{false};         ///< Its blocks or its number change (else it is a directory to check for moves).
};

/// Grows or shrinks an ext2, ext3 or ext4 volume, as resize2fs does. A grow adds block groups (their structures go
/// at their start) and uses reserved GDT blocks when the descriptors need more blocks. A shrink moves the blocks after
/// the new end to free blocks before it, moves the inodes of the removed groups to free inodes, and changes every
/// reference: extent trees, block pointers, extended attribute blocks, directory entries and checksums.
class ExtResizer final : public ClusterResizer {
public:
    /// Keeps the drive and the superblock.
    ExtResizer(RawDrive& drive, u64 offset, u64 bytes, std::span<const u8> super)
        : ClusterResizer(drive, offset, bytes), super_(super.begin(), super.end()), csum_(super) {}

    /// Checks the magic and the sizes of the superblock.
    [[nodiscard]] bool accepts(u32 sector) {
        if (le16(&super_[sb::magic]) != 0xEF53 || le32(&super_[sb::log_block_size]) > 6) {
            return false;
        }
        bs_ = 1024U << le32(&super_[sb::log_block_size]);
        bpg_ = le32(&super_[sb::blocks_per_group]);
        ipg_ = le32(&super_[sb::inodes_per_group]);
        first_data_ = le32(&super_[sb::first_data_block]);
        isz_ = le32(&super_[sb::rev_level]) == 0 ? 128U : le16(&super_[sb::inode_size]);
        incompat_ = le32(&super_[sb::feature_incompat]);
        compat_ = le32(&super_[sb::feature_compat]);
        ro_ = le32(&super_[sb::feature_ro_compat]);
        desc_size_ = (incompat_ & feature::incompat_64bit) != 0 ? le16(&super_[sb::desc_size]) : 32U;
        blocks_ = le32(&super_[sb::blocks_lo]);
        if ((incompat_ & feature::incompat_64bit) != 0) {
            blocks_ |= static_cast<u64>(le32(&super_[sb::blocks_hi])) << 32U;
        }
        return bs_ >= sector && bpg_ != 0 && bpg_ <= bs_ * 8 && ipg_ != 0 && ipg_ <= bs_ * 8 && isz_ >= 128 &&
               isz_ <= bs_ && (isz_ & (isz_ - 1)) == 0 && desc_size_ >= 32 && desc_size_ <= 1024 &&
               (desc_size_ & (desc_size_ - 1)) == 0 && blocks_ > first_data_ && first_data_ <= 1;
    }

    /// Checks the features and the state, then reads the descriptors and the bitmaps.
    Result<void> load() override {
        constexpr u32 known_incompat =
            feature::incompat_filetype | feature::incompat_extents | feature::incompat_64bit |
            feature::incompat_flex_bg | feature::incompat_csum_seed | feature::incompat_largedir |
            feature::incompat_inline_data | feature::incompat_encrypt | feature::incompat_casefold;
        if ((incompat_ & feature::incompat_recover) != 0) {
            return fail(ErrorCode::unsupported,
                        "The ext journal has changes that are not written. Mount the volume one time, or run e2fsck");
        }
        if ((incompat_ & ~known_incompat) != 0 || (ro_ & feature::ro_bigalloc) != 0 ||
            (compat_ & feature::compat_sparse_super2) != 0) {
            return fail(ErrorCode::unsupported,
                        "The ext volume has a feature that the resize does not know "
                        "(meta_bg, bigalloc, mmp, ea_inode or sparse_super2)");
        }
        if ((le16(&super_[sb::state]) & 3U) != 1 || le32(&super_[sb::last_orphan]) != 0) {
            return fail(ErrorCode::unsupported, "The ext volume is not clean. Run e2fsck first");
        }
        cluster_bytes_ = bs_;
        groups_ = group_count(blocks_);
        rsv_ = (compat_ & feature::compat_resize_inode) != 0 ? le16(&super_[sb::reserved_gdt]) : 0U;
        itb_ = static_cast<u32>((u64{ipg_} * isz_ + bs_ - 1) / bs_);
        const u64 desc_bytes = u64{groups_} * desc_size_;
        gdt_.resize(static_cast<usize>(desc_blocks(groups_) * bs_));
        if (auto r = read_at(u64{first_data_ + 1} * bs_, gdt_); !r.ok()) {
            return r.error();
        }
        gdt_.resize(static_cast<usize>(desc_bytes));
        used_ = ClusterMap(blocks_);
        if (first_data_ == 1) {
            used_.set(0, true);
        }
        std::vector<u8> block(bs_);
        for (u32 g = 0; g < groups_; ++g) {
            if (csum_.groups() && (flags(g) & gd::block_uninit) != 0) {
                continue;
            }
            if (desc_block(g, gd::block_bitmap_lo) >= blocks_) {
                return fail(ErrorCode::parse, "A block bitmap of the ext volume is after its end");
            }
            if (auto r = read_at(desc_block(g, gd::block_bitmap_lo) * bs_, block); !r.ok()) {
                return r.error();
            }
            const u64 first = group_first(g);
            const u64 len = group_len(g, blocks_);
            for (u64 i = 0; i < len; ++i) {
                if ((block[static_cast<usize>(i / 8)] >> (i % 8) & 1U) != 0) {
                    used_.set(first + i, true);
                }
            }
        }
        mark_uninit_groups();
        inodes_ = ClusterMap(u64{groups_} * ipg_);
        for (u32 g = 0; g < groups_; ++g) {
            if (csum_.groups() && (flags(g) & gd::inode_uninit) != 0) {
                continue;
            }
            if (auto r = read_at(desc_block(g, gd::inode_bitmap_lo) * bs_, block); !r.ok()) {
                return r.error();
            }
            for (u32 i = 0; i < ipg_; ++i) {
                if ((block[i / 8] >> (i % 8) & 1U) != 0) {
                    inodes_.set(u64{g} * ipg_ + i, true);
                }
            }
        }
        if (auto bad = read_inode(kBadBlocksInode); !bad.ok()) {
            return bad.error();
        } else if (le32(&bad.value()[ino::blocks_lo]) != 0) {
            return fail(ErrorCode::unsupported, "The ext volume has a list of bad blocks");
        }
        before_ = used_;
        return {};
    }

    /// Gives the limits: the smallest group count that holds the file blocks and the inodes, and the most groups
    /// that the GDT blocks and the reserved GDT blocks can describe.
    [[nodiscard]] ResizeLimits limits() const override {
        ResizeLimits l;
        l.file_system =
            (compat_ & feature::compat_has_journal) == 0 ? "ext2"
            : (incompat_ & (feature::incompat_extents | feature::incompat_64bit | feature::incompat_flex_bg)) != 0
                ? "ext4"
                : "ext3";
        l.bytes = blocks_ * bs_;
        l.cluster_bytes = bs_;
        const u64 used = used_.count_before(blocks_);
        l.used_bytes = used * bs_;
        const u64 file_blocks = used - std::min(used, metadata_blocks(groups_, total_gdt()) + 2);
        const u64 used_inodes = inodes_.count_before(inodes_.size());
        u64 min_blocks = blocks_;
        for (u32 g = 1; g <= groups_; ++g) {
            if (u64{g} * ipg_ < used_inodes + 16) {
                continue;
            }
            const u64 full = u64{g - 1} * bpg_;
            const u64 meta = metadata_blocks(g, total_gdt());
            const u64 need = file_blocks + meta + kShrinkMargin;
            if (full + bpg_ < need + 1) {
                continue;
            }
            const u64 last =
                std::max(need > full ? need - full : 0, backup_blocks(g - 1, total_gdt()) + 2 + itb_ + kLastGroupSlack);
            if (last > bpg_) {
                continue;
            }
            min_blocks = std::min(blocks_, first_data_ + full + last);
            break;
        }
        l.min_bytes = (min_blocks * bs_ + drive_.sector_size() - 1) / drive_.sector_size() * drive_.sector_size();
        const u64 dpb = bs_ / desc_size_;
        const u64 max_groups = u64{total_gdt()} * dpb;
        u64 max_blocks = first_data_ + max_groups * bpg_;
        if ((incompat_ & feature::incompat_64bit) == 0 || rsv_ != 0) {
            max_blocks = std::min<u64>(max_blocks, 0xFFFFFFFFULL);
        }
        l.max_bytes = std::max(max_blocks * bs_, l.bytes);
        return l;
    }

protected:
    /// Finds the new group count, then grows or shrinks.
    Result<void> apply(u64 new_bytes) override {
        u64 new_blocks = new_bytes / bs_;
        u32 new_groups = group_count(new_blocks);
        const u64 last = new_blocks - group_first(new_groups - 1);
        if (new_groups > 1 && last < backup_blocks(new_groups - 1, total_gdt()) + 2 + itb_ + kLastGroupSlack) {
            --new_groups;
            new_blocks = group_first(new_groups);
        }
        if (new_blocks == blocks_) {
            return {};
        }
        return new_blocks > blocks_ ? grow(new_blocks, new_groups) : shrink(new_blocks, new_groups);
    }

    /// Gives the blocks of the volume.
    [[nodiscard]] u64 cluster_count() const noexcept override { return blocks_; }
    /// Gives the byte offset of a block.
    [[nodiscard]] u64 cluster_offset(u64 index) const noexcept override { return index * bs_; }

private:
    // --- Geometry ---

    /// Gives the groups of a block count.
    [[nodiscard]] u32 group_count(u64 blocks) const noexcept {
        return static_cast<u32>((blocks - first_data_ + bpg_ - 1) / bpg_);
    }
    /// Gives the first block of a group.
    [[nodiscard]] u64 group_first(u32 g) const noexcept { return first_data_ + u64{g} * bpg_; }
    /// Gives the blocks of a group for a block count.
    [[nodiscard]] u64 group_len(u32 g, u64 blocks) const noexcept {
        return std::min<u64>(bpg_, blocks - group_first(g));
    }
    /// Gives the group of a block.
    [[nodiscard]] u32 group_of(u64 block) const noexcept { return static_cast<u32>((block - first_data_) / bpg_); }
    /// Gives the blocks of descriptors for a group count.
    [[nodiscard]] u32 desc_blocks(u32 groups) const noexcept {
        const u32 dpb = bs_ / desc_size_;
        return (groups + dpb - 1) / dpb;
    }
    /// Gives the GDT blocks and the reserved GDT blocks of each copy, which a resize keeps the same.
    [[nodiscard]] u32 total_gdt() const noexcept { return desc_blocks(groups_) + rsv_; }
    /// Tells if a group has a copy of the superblock and of the descriptors.
    [[nodiscard]] bool has_super(u32 g) const noexcept {
        if (g <= 1 || (ro_ & feature::ro_sparse_super) == 0) {
            return true;
        }
        return (g & 1U) != 0 && (power_of(g, 3) || power_of(g, 5) || power_of(g, 7));
    }
    /// Gives the blocks of the superblock and descriptor copy of a group.
    [[nodiscard]] u64 backup_blocks(u32 g, u32 gdt) const noexcept { return has_super(g) ? 1U + gdt : 0U; }
    /// Gives the blocks of the structures of the first groups: the copies, the bitmaps and the inode tables.
    [[nodiscard]] u64 metadata_blocks(u32 groups, u32 gdt) const noexcept {
        u64 n = 0;
        for (u32 g = 0; g < groups; ++g) {
            n += backup_blocks(g, gdt) + 2 + itb_;
        }
        return n;
    }

    // --- Descriptors ---

    /// Gives the bytes of the descriptor of a group.
    [[nodiscard]] std::span<u8> desc(u32 g) noexcept {
        return std::span<u8>(gdt_).subspan(usize{g} * desc_size_, desc_size_);
    }
    /// Reads a block number of a descriptor (the low half at lo, the high half 32 bytes later).
    [[nodiscard]] u64 desc_block(u32 g, usize lo) const noexcept {
        const u8* d = &gdt_[usize{g} * desc_size_];
        u64 v = le32(d + lo);
        if (desc_size_ >= 64) {
            v |= static_cast<u64>(le32(d + lo + 0x20)) << 32U;
        }
        return v;
    }
    /// Writes a block number of a descriptor.
    void set_desc_block(u32 g, usize lo, u64 v) noexcept {
        u8* d = &gdt_[usize{g} * desc_size_];
        put_le32(d + lo, static_cast<u32>(v));
        if (desc_size_ >= 64) {
            put_le32(d + lo + 0x20, static_cast<u32>(v >> 32U));
        }
    }
    /// Reads a count of a descriptor (the low half at lo, the high half at hi).
    [[nodiscard]] u32 desc_count(u32 g, usize lo, usize hi) const noexcept {
        const u8* d = &gdt_[usize{g} * desc_size_];
        u32 v = le16(d + lo);
        if (desc_size_ >= 64) {
            v |= static_cast<u32>(le16(d + hi)) << 16U;
        }
        return v;
    }
    /// Writes a count of a descriptor.
    void set_desc_count(u32 g, usize lo, usize hi, u32 v) noexcept {
        u8* d = &gdt_[usize{g} * desc_size_];
        put_le16(d + lo, static_cast<u16>(v));
        if (desc_size_ >= 64) {
            put_le16(d + hi, static_cast<u16>(v >> 16U));
        }
    }
    /// Gives the flags of a group.
    [[nodiscard]] u16 flags(u32 g) const noexcept { return le16(&gdt_[usize{g} * desc_size_ + gd::flags]); }
    /// Sets the flags of a group.
    void set_flags(u32 g, u16 f) noexcept { put_le16(&gdt_[usize{g} * desc_size_ + gd::flags], f); }
    /// Gives the inodes of a group that are initialized in its table.
    [[nodiscard]] u32 initialized_inodes(u32 g) const noexcept {
        if (!csum_.groups()) {
            return ipg_;
        }
        if ((flags(g) & gd::inode_uninit) != 0) {
            return 0;
        }
        return ipg_ - std::min(ipg_, desc_count(g, gd::itable_unused_lo, gd::itable_unused_hi));
    }

    /// Marks the blocks of the groups with BLOCK_UNINIT, whose bitmaps are not on the disk: the copies of the
    /// superblock and descriptors, and the bitmaps and inode tables of any group that are in them.
    void mark_uninit_groups() {
        if (!csum_.groups()) {
            return;
        }
        const auto uninit = [&](u64 b) { return b < blocks_ && (flags(group_of(b)) & gd::block_uninit) != 0; };
        for (u32 g = 0; g < groups_; ++g) {
            if ((flags(g) & gd::block_uninit) != 0) {
                for (u64 i = 0; i < backup_blocks(g, total_gdt()); ++i) {
                    used_.set(group_first(g) + i, true);
                }
            }
        }
        for (u32 g = 0; g < groups_; ++g) {
            for (const u64 b : {desc_block(g, gd::block_bitmap_lo), desc_block(g, gd::inode_bitmap_lo)}) {
                if (uninit(b)) {
                    used_.set(b, true);
                }
            }
            const u64 table = desc_block(g, gd::inode_table_lo);
            for (u64 i = 0; i < itb_; ++i) {
                if (uninit(table + i)) {
                    used_.set(table + i, true);
                }
            }
        }
    }

    // --- Blocks and inodes ---

    /// Reads one block.
    Result<std::vector<u8>> read_block(u64 b) {
        std::vector<u8> out(bs_);
        if (auto r = read_at(b * bs_, out); !r.ok()) {
            return r.error();
        }
        return out;
    }
    /// Gives the cached block that the end writes, read from the volume the first time.
    Result<std::vector<u8>*> cached(u64 b) {
        auto it = cache_.find(b);
        if (it == cache_.end()) {
            auto block = read_block(b);
            if (!block.ok()) {
                return block.error();
            }
            it = cache_.emplace(b, std::move(block).value()).first;
        }
        return &it->second;
    }
    /// Gives the block and the byte offset of an inode in its table.
    [[nodiscard]] std::pair<u64, usize> inode_place(u32 number) const noexcept {
        const u32 g = (number - 1) / ipg_;
        const u64 at = u64{(number - 1) % ipg_} * isz_;
        return {desc_block(g, gd::inode_table_lo) + at / bs_, static_cast<usize>(at % bs_)};
    }
    /// Reads an inode (from the cache when it is there).
    Result<std::vector<u8>> read_inode(u32 number) {
        const auto [b, at] = inode_place(number);
        auto block = cached(b);
        if (!block.ok()) {
            return block.error();
        }
        return std::vector<u8>(block.value()->begin() + static_cast<std::ptrdiff_t>(at),
                               block.value()->begin() + static_cast<std::ptrdiff_t>(at + isz_));
    }
    /// Puts an inode with its checksum into the cache of its table.
    Result<void> write_inode(u32 number, std::vector<u8> raw) {
        csum_.set_inode(raw, number);
        const auto [b, at] = inode_place(number);
        auto block = cached(b);
        if (!block.ok()) {
            return block.error();
        }
        std::copy(raw.begin(), raw.end(), block.value()->begin() + static_cast<std::ptrdiff_t>(at));
        return {};
    }
    /// Tells if an inode has blocks of its own: a regular file, a directory or a symlink that is not fast, and
    /// no inline data.
    [[nodiscard]] static bool has_blocks(std::span<const u8> raw) noexcept {
        const u16 type = le16(&raw[ino::mode]) & kTypeMask;
        if ((le32(&raw[ino::flags]) & ino::flag_inline_data) != 0) {
            return false;
        }
        if (type == kTypeLink) {
            const u64 size = le32(&raw[ino::size_lo]);
            return (le32(&raw[ino::flags]) & ino::flag_extents) != 0 ? true : size >= 60;
        }
        return type == kTypeFile || type == kTypeDir || (le32(&raw[ino::blocks_lo]) != 0 && type == 0);
    }
    /// Gives the extended attribute block of an inode, or 0.
    [[nodiscard]] static u64 xattr_block(std::span<const u8> raw) noexcept {
        return le32(&raw[ino::file_acl_lo]) | (static_cast<u64>(le16(&raw[ino::file_acl_hi])) << 32U);
    }

    // --- Block walk (read only) ---

    /// Calls visit(first, count) for each block run that an inode uses: its tree or pointer blocks, its data and its
    /// extended attribute block.
    template <typename Visit>
    Result<void> walk(std::span<const u8> raw, Visit&& visit) {
        if (const u64 x = xattr_block(raw); x != 0) {
            visit(x, 1);
        }
        if (!has_blocks(raw)) {
            return {};
        }
        if ((le32(&raw[ino::flags]) & ino::flag_extents) != 0) {
            return walk_extents(raw.subspan(ino::block, 60), visit, 0);
        }
        for (usize i = 0; i < 12; ++i) {
            if (const u32 p = le32(&raw[ino::block + 4 * i]); p != 0) {
                visit(p, 1);
            }
        }
        for (u32 level = 1; level <= 3; ++level) {
            if (const u32 p = le32(&raw[ino::block + 4 * (11 + usize{level})]); p != 0) {
                if (auto r = walk_pointers(p, level, visit); !r.ok()) {
                    return r;
                }
            }
        }
        return {};
    }
    /// Walks one node of an extent tree.
    template <typename Visit>
    Result<void> walk_extents(std::span<const u8> node, Visit& visit, u32 level) {
        if (le16(&node[0]) != ext::kExtentMagic || level > 8) {
            return fail(ErrorCode::parse, "An extent tree of the ext volume is damaged");
        }
        const u16 depth = le16(&node[6]);
        const usize n = std::min<usize>(le16(&node[2]), (node.size() - 12) / 12);
        if (depth == 0) {
            for (const auto& e : ext::read_leaf(node)) {
                if (e.count != 0) {
                    visit(e.start, e.count);
                }
            }
            return {};
        }
        for (usize i = 0; i < n; ++i) {
            const u8* e = &node[12 + 12 * i];
            const u64 child = le32(e + 4) | (static_cast<u64>(le16(e + 8)) << 32U);
            visit(child, 1);
            auto block = read_block(child);
            if (!block.ok()) {
                return block.error();
            }
            if (auto r = walk_extents(block.value(), visit, level + 1); !r.ok()) {
                return r;
            }
        }
        return {};
    }
    /// Walks an indirect block of a level (1 for single, 2 for double, 3 for triple).
    template <typename Visit>
    Result<void> walk_pointers(u64 b, u32 level, Visit& visit) {
        visit(b, 1);
        auto block = read_block(b);
        if (!block.ok()) {
            return block.error();
        }
        for (usize i = 0; i < bs_ / 4; ++i) {
            const u32 p = le32(&block.value()[4 * i]);
            if (p == 0) {
                continue;
            }
            if (level == 1) {
                visit(p, 1);
            } else if (auto r = walk_pointers(p, level - 1, visit); !r.ok()) {
                return r;
            }
        }
        return {};
    }

    // --- Grow ---

    /// Adds the new groups with their structures at their start, and uses reserved GDT blocks for more descriptors.
    Result<void> grow(u64 new_blocks, u32 new_groups) {
        const u32 old_groups = groups_;
        const u32 old_desc = desc_blocks(old_groups);
        const u32 new_desc = desc_blocks(new_groups);
        if (new_desc > total_gdt()) {
            return fail(ErrorCode::invalid_argument, "The ext volume has too few reserved GDT blocks for the new size");
        }
        rsv_ -= std::min(rsv_, new_desc - old_desc);
        used_.resize(new_blocks);
        gdt_.resize(usize{new_groups} * desc_size_, 0);
        inodes_.resize(u64{new_groups} * ipg_);
        blocks_ = new_blocks;
        groups_ = new_groups;
        for (u32 g = old_groups; g < new_groups; ++g) {
            const u64 first = group_first(g);
            const u64 meta = first + backup_blocks(g, total_gdt());
            for (u64 b = first; b < meta + 2 + itb_; ++b) {
                used_.set(b, true);
            }
            set_desc_block(g, gd::block_bitmap_lo, meta);
            set_desc_block(g, gd::inode_bitmap_lo, meta + 1);
            set_desc_block(g, gd::inode_table_lo, meta + 2);
            set_desc_count(g, gd::used_dirs_lo, gd::used_dirs_hi, 0);
            if (csum_.groups()) {
                set_flags(g, gd::inode_uninit);
                set_desc_count(g, gd::itable_unused_lo, gd::itable_unused_hi, ipg_);
            } else {
                set_flags(g, 0);
                if (auto z = zero_blocks(meta + 2, itb_); !z.ok()) {
                    return z;
                }
            }
            dirty_inode_bitmaps_.push_back(g);
            report(0.1 + 0.6 * static_cast<f64>(g - old_groups + 1) / static_cast<f64>(new_groups - old_groups));
        }
        return finish(old_groups);
    }

    /// Writes zeros over blocks, 1 MiB at a time.
    Result<void> zero_blocks(u64 first, u64 count) {
        const std::vector<u8> zeros(static_cast<usize>(std::min<u64>(count * bs_, 1U << 20U)), 0);
        for (u64 at = first * bs_, end = (first + count) * bs_; at < end; at += zeros.size()) {
            if (auto w = write_at(
                    at, std::span<const u8>(zeros).first(static_cast<usize>(std::min<u64>(zeros.size(), end - at))));
                !w.ok()) {
                return w;
            }
        }
        return {};
    }

    // --- Shrink ---

    /// Moves the blocks and inodes out of the removed range, changes each reference, and cuts the groups.
    Result<void> shrink(u64 new_blocks, u32 new_groups) {
        const u32 old_groups = groups_;
        for (u32 g = 0; g < new_groups; ++g) {
            for (const u64 b : {desc_block(g, gd::block_bitmap_lo), desc_block(g, gd::inode_bitmap_lo),
                                desc_block(g, gd::inode_table_lo) + itb_ - 1}) {
                if (b >= new_blocks) {
                    return fail(ErrorCode::unsupported,
                                "The bitmaps or the inode table of a kept group are after the new end");
                }
            }
        }
        if ((compat_ & feature::compat_resize_inode) != 0) {
            auto resize = read_inode(kResizeInode);
            if (!resize.ok()) {
                return resize.error();
            }
            if (le32(&resize.value()[ino::block + 4 * 13]) >= new_blocks) {
                return fail(ErrorCode::unsupported, "The resize inode of the ext volume is after the new end");
            }
        }
        // The structures of the removed groups are free now, also where flex_bg put them before the new end.
        for (u32 g = new_groups; g < old_groups; ++g) {
            used_.set(desc_block(g, gd::block_bitmap_lo), false);
            used_.set(desc_block(g, gd::inode_bitmap_lo), false);
            for (u64 i = 0; i < itb_; ++i) {
                used_.set(desc_block(g, gd::inode_table_lo) + i, false);
            }
            for (u64 i = 0; i < backup_blocks(g, total_gdt()); ++i) {
                used_.set(group_first(g) + i, false);
            }
        }
        // Fewer descriptor blocks: the freed blocks become reserved GDT blocks (as resize2fs does), or free blocks
        // without a resize inode.
        const u32 old_desc = desc_blocks(old_groups);
        const u32 new_desc = desc_blocks(new_groups);
        if (new_desc < old_desc && rsv_ == 0 && (compat_ & feature::compat_resize_inode) == 0) {
            for (u32 g = 0; g < new_groups; ++g) {
                if (has_super(g)) {
                    for (u32 i = new_desc; i < old_desc; ++i) {
                        used_.set(group_first(g) + 1 + i, false);
                    }
                }
            }
        } else {
            // The resize inode lists at most one block of pointers: the reserved GDT blocks after that are free.
            const u32 old_total = old_desc + rsv_;
            rsv_ = std::min(rsv_ + old_desc - new_desc, bs_ / 4);
            for (u32 g = 0; g < new_groups; ++g) {
                if (has_super(g)) {
                    for (u32 i = new_desc + rsv_; i < old_total; ++i) {
                        used_.set(group_first(g) + 1 + i, false);
                    }
                }
            }
        }
        report(0.02);

        // Read each used inode once: find the inodes with blocks after the end, and the inodes that must move.
        std::vector<InodeWork> work;
        ClusterMap referenced(blocks_ - new_blocks);
        bool any_move = false;
        std::vector<u8> table;
        for (u32 g = 0; g < old_groups; ++g) {
            const u32 init = initialized_inodes(g);
            if (init == 0) {
                continue;
            }
            table.resize(static_cast<usize>((u64{init} * isz_ + bs_ - 1) / bs_ * bs_));
            if (auto r = read_at(desc_block(g, gd::inode_table_lo) * bs_, table); !r.ok()) {
                return r;
            }
            for (u32 i = 0; i < init; ++i) {
                const u32 number = g * ipg_ + i + 1;
                if (!inodes_.used(number - 1) || number == kResizeInode) {
                    continue;
                }
                std::span<const u8> raw(&table[usize{i} * isz_], isz_);
                bool beyond = false;
                auto walked = walk(raw, [&](u64 first, u64 count) {
                    for (u64 b = std::max(first, new_blocks); b < first + count && b < blocks_; ++b) {
                        referenced.set(b - new_blocks, true);
                        beyond = true;
                    }
                });
                if (!walked.ok()) {
                    return walked;
                }
                const bool moves = g >= new_groups;
                const bool dir = (le16(&raw[ino::mode]) & kTypeMask) == kTypeDir;
                any_move = any_move || moves;
                const bool needed = beyond || moves;
                if (needed || dir) {
                    work.push_back({number, number, std::vector<u8>(raw.begin(), raw.end()), {}, dir, needed});
                }
            }
            report(0.02 + 0.08 * static_cast<f64>(g + 1) / static_cast<f64>(old_groups));
        }
        for (u64 b = new_blocks; b < blocks_; ++b) {
            if (used_.used(b) != referenced.used(b - new_blocks)) {
                return fail(ErrorCode::parse,
                            "The block bitmap of the ext volume does not agree with its files. "
                            "Run e2fsck first");
            }
        }
        if (!any_move) {
            std::erase_if(work, [](const InodeWork& w) { return !w.needed; });
        }
        if (any_move && (incompat_ & feature::incompat_inline_data) != 0) {
            return fail(ErrorCode::unsupported, "Inodes of an ext volume with inline data cannot move");
        }

        // Plan the moves of the blocks and of the inodes, and the new trees, before the first write.
        auto remap = plan_moves(new_blocks);
        if (!remap.ok()) {
            return remap.error();
        }
        new_blocks_ = new_blocks;
        if (auto r = plan_inode_moves(work, new_groups); !r.ok()) {
            return r;
        }
        std::unordered_map<u32, u32> renumber;
        for (const auto& w : work) {
            if (w.new_number != w.number) {
                renumber.emplace(w.number, w.new_number);
            }
        }
        std::map<u64, std::vector<u8>> writes;
        for (auto& w : work) {
            if (auto r = remap_inode(w, remap.value(), writes); !r.ok()) {
                return r;
            }
        }
        if (!renumber.empty()) {
            for (auto& w : work) {
                if (w.directory) {
                    if (auto r = fix_directory(w, renumber, writes); !r.ok()) {
                        return r;
                    }
                }
            }
            for (const usize field :
                 {sb::lpf_ino, sb::prj_quota_inum, sb::orphan_file_inum, sb::usr_quota_inum, sb::grp_quota_inum}) {
                if (const auto it = renumber.find(le32(&super_[field])); it != renumber.end()) {
                    put_le32(&super_[field], it->second);
                }
            }
        }
        report(0.15);

        // Copy the data, then write the changed blocks over the copies, then the inodes.
        if (auto c = copy_moves(remap.value(), 0.15, 0.85); !c.ok()) {
            return c;
        }
        for (const auto& [b, data] : writes) {
            if (auto w = write_at(b * bs_, data); !w.ok()) {
                return w;
            }
        }
        for (auto& w : work) {
            if (w.number == kJournalInode) {
                for (usize i = 0; i < 15; ++i) {
                    put_le32(&super_[sb::jnl_blocks + 4 * i], le32(&w.raw[ino::block + 4 * i]));
                }
            }
            if (auto r = write_inode(w.new_number, std::move(w.raw)); !r.ok()) {
                return r;
            }
        }
        used_.resize(new_blocks);
        gdt_.resize(usize{new_groups} * desc_size_);
        inodes_.resize(u64{new_groups} * ipg_);
        blocks_ = new_blocks;
        groups_ = new_groups;
        return finish(new_groups);
    }

    /// Gives the inode of the orphan file, or 0.
    [[nodiscard]] u32 orphan_inode() const noexcept {
        return (compat_ & feature::compat_orphan_file) != 0 ? le32(&super_[sb::orphan_file_inum]) : 0U;
    }

    /// Gives each inode of a removed group the lowest free inode of a kept group, and keeps the counts and the
    /// uninit state of the groups right. A slot after the initialized part of a table gets zeros before it.
    Result<void> plan_inode_moves(std::vector<InodeWork>& work, u32 new_groups) {
        u64 cursor = le32(&super_[sb::first_ino]);
        for (auto& w : work) {
            const u32 old_group = (w.number - 1) / ipg_;
            if (old_group < new_groups) {
                continue;
            }
            const u64 slot = inodes_.next_free(cursor - 1, u64{new_groups} * ipg_);
            if (slot >= u64{new_groups} * ipg_) {
                return fail(ErrorCode::invalid_argument, "The ext volume has too few free inodes for the new size");
            }
            cursor = slot + 2;
            inodes_.set(slot, true);
            inodes_.set(w.number - 1, false);
            w.new_number = static_cast<u32>(slot + 1);
            const u32 g = static_cast<u32>(slot / ipg_);
            const u32 index = static_cast<u32>(slot % ipg_);
            const u32 init = initialized_inodes(g);
            if (index >= init) {
                const std::vector<u8> zeros(isz_, 0);
                for (u32 i = init; i < index; ++i) {
                    if (auto r = write_inode_raw(g * ipg_ + i + 1, zeros); !r.ok()) {
                        return r;
                    }
                }
                set_flags(g, static_cast<u16>(flags(g) & ~gd::inode_uninit));
                set_desc_count(g, gd::itable_unused_lo, gd::itable_unused_hi, ipg_ - index - 1);
            }
            if (w.directory) {
                set_desc_count(g, gd::used_dirs_lo, gd::used_dirs_hi,
                               desc_count(g, gd::used_dirs_lo, gd::used_dirs_hi) + 1);
            }
            dirty_inode_bitmaps_.push_back(g);
        }
        return {};
    }

    /// Puts bytes into the table slot of an inode, without a checksum.
    Result<void> write_inode_raw(u32 number, std::span<const u8> raw) {
        const auto [b, at] = inode_place(number);
        auto block = cached(b);
        if (!block.ok()) {
            return block.error();
        }
        std::copy(raw.begin(), raw.end(), block.value()->begin() + static_cast<std::ptrdiff_t>(at));
        return {};
    }

    /// Changes the block references of an inode: the extended attribute block, then the extent tree or the block
    /// pointers. The changed blocks go into writes at their new places, with the checksums of the new inode number.
    Result<void> remap_inode(InodeWork& w, const ClusterRemap& remap, std::map<u64, std::vector<u8>>& writes) {
        if (const u64 x = xattr_block(w.raw); x != 0) {
            const u64 nx = remap.map(x);
            if (!writes.contains(nx)) {
                auto block = read_block(x);
                if (!block.ok()) {
                    return block.error();
                }
                csum_.set_xattr_block(block.value(), nx);
                writes[nx] = std::move(block).value();
            }
            put_le32(&w.raw[ino::file_acl_lo], static_cast<u32>(nx));
            put_le16(&w.raw[ino::file_acl_hi], static_cast<u16>(nx >> 32U));
        }
        if (!has_blocks(w.raw)) {
            return {};
        }
        const u32 seed = csum_.inode_seed(w.new_number, le32(&w.raw[ino::generation]));
        const bool keep_runs = w.directory || w.number == orphan_inode();
        if ((le32(&w.raw[ino::flags]) & ino::flag_extents) != 0) {
            std::vector<u8> root(w.raw.begin() + ino::block, w.raw.begin() + ino::block + 60);
            if (auto r = remap_node(root, true, w, seed, remap, writes, keep_runs); !r.ok()) {
                return r;
            }
            std::copy(root.begin(), root.end(), w.raw.begin() + ino::block);
        } else {
            u64 logical = 0;
            for (usize i = 0; i < 15; ++i) {
                const u32 p = le32(&w.raw[ino::block + 4 * i]);
                const u32 level = i < 12 ? 0U : static_cast<u32>(i - 11);
                const u64 span = level == 0 ? 1 : ipow(bs_ / 4, level);
                if (p != 0) {
                    if (level == 0 && keep_runs) {
                        w.runs.push_back({logical, p, remap.map(p), 1});
                    }
                    if (level > 0) {
                        if (auto r = remap_pointers(p, level, logical, w, remap, writes, keep_runs); !r.ok()) {
                            return r;
                        }
                    }
                    put_le32(&w.raw[ino::block + 4 * i], static_cast<u32>(remap.map(p)));
                }
                logical += span;
            }
        }
        if (w.number == orphan_inode() && csum_.metadata()) {
            for (const auto& run : w.runs) {
                for (u64 i = 0; i < run.count && (run.from != run.to || w.new_number != w.number); ++i) {
                    auto block = read_block(run.from + i);
                    if (!block.ok()) {
                        return block.error();
                    }
                    csum_.set_orphan_block(block.value(), seed, run.to + i);
                    writes[run.to + i] = std::move(block).value();
                }
            }
        }
        return {};
    }

    /// Gives base to the power exp.
    [[nodiscard]] static u64 ipow(u64 base, u32 exp) noexcept {
        u64 v = 1;
        for (u32 i = 0; i < exp; ++i) {
            v *= base;
        }
        return v;
    }

    /// Changes the pointers of an indirect block and puts it at its new place.
    Result<void> remap_pointers(u64 b, u32 level, u64 logical, InodeWork& w, const ClusterRemap& remap,
                                std::map<u64, std::vector<u8>>& writes, bool keep_runs) {
        auto block = read_block(b);
        if (!block.ok()) {
            return block.error();
        }
        auto& data = block.value();
        const u64 per = ipow(bs_ / 4, level - 1);
        for (usize i = 0; i < bs_ / 4; ++i) {
            const u32 p = le32(&data[4 * i]);
            if (p == 0) {
                continue;
            }
            if (level > 1) {
                if (auto r = remap_pointers(p, level - 1, logical + i * per, w, remap, writes, keep_runs); !r.ok()) {
                    return r;
                }
            } else if (keep_runs) {
                w.runs.push_back({logical + i, p, remap.map(p), 1});
            }
            put_le32(&data[4 * i], static_cast<u32>(remap.map(p)));
        }
        writes[remap.map(b)] = std::move(data);
        return {};
    }

    /// Changes one node of an extent tree: a leaf splits its extents at the edges of the moves; an index node
    /// changes the places of its children. A full root leaf gets a new leaf block below it.
    Result<void> remap_node(std::vector<u8>& node, bool root, InodeWork& w, u32 seed, const ClusterRemap& remap,
                            std::map<u64, std::vector<u8>>& writes, bool keep_runs) {
        if (le16(&node[0]) != ext::kExtentMagic) {
            return fail(ErrorCode::parse, "An extent tree of the ext volume is damaged");
        }
        const u16 depth = le16(&node[6]);
        const u16 max = le16(&node[4]);
        if (depth == 0) {
            std::vector<ext::Extent> out;
            for (const auto& e : ext::read_leaf(node)) {
                u64 logical = e.logical;
                for (const auto& piece : remap.pieces(e.start, e.count)) {
                    out.push_back({static_cast<u32>(logical), static_cast<u16>(piece.count), e.unwritten, piece.to});
                    if (keep_runs && !e.unwritten) {
                        w.runs.push_back({logical, piece.from, piece.to, piece.count});
                    }
                    logical += piece.count;
                }
            }
            if (out.size() <= max) {
                ext::write_leaf(node, out);
                return {};
            }
            const u16 leaf_max = static_cast<u16>((bs_ - 12) / 12);
            if (!root || out.size() > leaf_max) {
                return fail(ErrorCode::unsupported, "A file of the ext volume is too fragmented to move");
            }
            auto leaf_block = take_cluster(first_data_, new_blocks_);
            if (!leaf_block.ok()) {
                return leaf_block.error();
            }
            std::vector<u8> leaf(bs_, 0);
            put_le16(&leaf[0], ext::kExtentMagic);
            put_le16(&leaf[4], leaf_max);
            ext::write_leaf(leaf, out);
            csum_.set_extent_block(leaf, seed);
            writes[leaf_block.value()] = std::move(leaf);
            put_le16(&node[2], 1);
            put_le16(&node[6], 1);
            put_le32(&node[12], out.front().logical);
            put_le32(&node[16], static_cast<u32>(leaf_block.value()));
            put_le16(&node[20], static_cast<u16>(leaf_block.value() >> 32U));
            put_le16(&node[22], 0);
            const bool huge = (le32(&w.raw[ino::flags]) & ino::flag_huge_file) != 0;
            const u64 blocks = le32(&w.raw[ino::blocks_lo]) | (static_cast<u64>(le16(&w.raw[ino::blocks_hi])) << 32U);
            const u64 added = blocks + (huge ? 1U : bs_ / 512);
            put_le32(&w.raw[ino::blocks_lo], static_cast<u32>(added));
            put_le16(&w.raw[ino::blocks_hi], static_cast<u16>(added >> 32U));
            return {};
        }
        const usize n = std::min<usize>(le16(&node[2]), max);
        for (usize i = 0; i < n; ++i) {
            u8* e = &node[12 + 12 * i];
            const u64 child = le32(e + 4) | (static_cast<u64>(le16(e + 8)) << 32U);
            auto block = read_block(child);
            if (!block.ok()) {
                return block.error();
            }
            if (le16(&block.value()[6]) + 1U != depth) {
                return fail(ErrorCode::parse, "An extent tree of the ext volume is damaged");
            }
            if (auto r = remap_node(block.value(), false, w, seed, remap, writes, keep_runs); !r.ok()) {
                return r;
            }
            csum_.set_extent_block(block.value(), seed);
            const u64 moved = remap.map(child);
            writes[moved] = std::move(block).value();
            put_le32(e + 4, static_cast<u32>(moved));
            put_le16(e + 8, static_cast<u16>(moved >> 32U));
        }
        return {};
    }

    /// Changes the inode numbers of the entries of each block of a directory, and sets the block checksums with the
    /// new number of the directory.
    Result<void> fix_directory(const InodeWork& w, const std::unordered_map<u32, u32>& renumber,
                               std::map<u64, std::vector<u8>>& writes) {
        const u32 seed = csum_.inode_seed(w.new_number, le32(&w.raw[ino::generation]));
        const bool moved = w.new_number != w.number;
        for (const auto& run : w.runs) {
            for (u64 i = 0; i < run.count; ++i) {
                const u64 to = run.to + i;
                std::vector<u8> block;
                if (auto it = writes.find(to); it != writes.end()) {
                    block = it->second;
                } else if (auto read = read_block(run.from + i); read.ok()) {
                    block = std::move(read).value();
                } else {
                    return read.error();
                }
                bool changed = moved;
                for (usize at = 0; at + 8 <= block.size();) {
                    const u16 rec = le16(&block[at + 4]);
                    if (rec < 8 || at + rec > block.size()) {
                        break;
                    }
                    if (const auto it = renumber.find(le32(&block[at])); it != renumber.end()) {
                        put_le32(&block[at], it->second);
                        changed = true;
                    }
                    at += rec;
                }
                if (changed) {
                    csum_.set_dir_block(block, seed);
                    writes[to] = std::move(block);
                }
            }
        }
        return {};
    }

    // --- The end of both ---

    /// Rebuilds the resize inode, writes the bitmaps that changed, the descriptors and every copy of the
    /// superblock.
    Result<void> finish(u32 first_changed_group) {
        if ((compat_ & feature::compat_resize_inode) != 0) {
            if (auto r = rebuild_resize_inode(); !r.ok()) {
                return r;
            }
        }
        // Counts of each group and of the volume.
        u64 free_blocks = 0;
        u64 free_inodes = 0;
        std::vector<u8> bits(bs_);
        const usize block_bytes = bpg_ / 8;
        for (u32 g = 0; g < groups_; ++g) {
            const u64 first = group_first(g);
            const u64 len = group_len(g, blocks_);
            u64 free = 0;
            bool changed = g >= first_changed_group || g + 1 == groups_;
            for (u64 i = 0; i < len; ++i) {
                const bool on = used_.used(first + i);
                free += on ? 0 : 1;
                changed = changed || (first + i < before_.size() ? on != before_.used(first + i) : true);
            }
            set_desc_count(g, gd::free_blocks_lo, gd::free_blocks_hi, static_cast<u32>(free));
            free_blocks += free;
            if (changed || (csum_.groups() && (flags(g) & gd::block_uninit) != 0 && g + 1 == groups_)) {
                std::fill(bits.begin(), bits.end(), u8{0xFF});
                std::fill(bits.begin(), bits.begin() + static_cast<std::ptrdiff_t>(block_bytes), u8{0});
                for (u64 i = 0; i < bpg_; ++i) {
                    if (i >= len || used_.used(first + i)) {
                        bits[static_cast<usize>(i / 8)] |= static_cast<u8>(1U << (i % 8));
                    }
                }
                const u32 c = csum_.bitmap(std::span<const u8>(bits).first(block_bytes));
                put_le16(&desc(g)[gd::block_bitmap_csum_lo], static_cast<u16>(c & 0xFFFFU));
                if (desc_size_ >= 64) {
                    put_le16(&desc(g)[gd::block_bitmap_csum_hi], static_cast<u16>(c >> 16U));
                }
                set_flags(g, static_cast<u16>(flags(g) & ~gd::block_uninit));
                if (auto w = write_at(desc_block(g, gd::block_bitmap_lo) * bs_, bits); !w.ok()) {
                    return w;
                }
            }
            const u64 used_inodes = inodes_.count_before(u64{g + 1} * ipg_) - inodes_.count_before(u64{g} * ipg_);
            set_desc_count(g, gd::free_inodes_lo, gd::free_inodes_hi, static_cast<u32>(ipg_ - used_inodes));
            free_inodes += ipg_ - used_inodes;
        }
        std::sort(dirty_inode_bitmaps_.begin(), dirty_inode_bitmaps_.end());
        dirty_inode_bitmaps_.erase(std::unique(dirty_inode_bitmaps_.begin(), dirty_inode_bitmaps_.end()),
                                   dirty_inode_bitmaps_.end());
        for (const u32 g : dirty_inode_bitmaps_) {
            if (g >= groups_) {
                continue;
            }
            std::fill(bits.begin(), bits.end(), u8{0xFF});
            std::fill(bits.begin(), bits.begin() + static_cast<std::ptrdiff_t>(ipg_ / 8), u8{0});
            for (u32 i = 0; i < ipg_; ++i) {
                if (inodes_.used(u64{g} * ipg_ + i)) {
                    bits[i / 8] |= static_cast<u8>(1U << (i % 8));
                }
            }
            const u32 c = csum_.bitmap(std::span<const u8>(bits).first(ipg_ / 8));
            put_le16(&desc(g)[gd::inode_bitmap_csum_lo], static_cast<u16>(c & 0xFFFFU));
            if (desc_size_ >= 64) {
                put_le16(&desc(g)[gd::inode_bitmap_csum_hi], static_cast<u16>(c >> 16U));
            }
            if (auto w = write_at(desc_block(g, gd::inode_bitmap_lo) * bs_, bits); !w.ok()) {
                return w;
            }
        }
        for (u32 g = 0; g < groups_; ++g) {
            csum_.set_group(desc(g), g);
        }
        report(0.9);

        // The superblock.
        const u64 old_blocks =
            le32(&super_[sb::blocks_lo]) |
            ((incompat_ & feature::incompat_64bit) != 0 ? static_cast<u64>(le32(&super_[sb::blocks_hi])) << 32U : 0U);
        const u64 old_r =
            le32(&super_[sb::r_blocks_lo]) |
            ((incompat_ & feature::incompat_64bit) != 0 ? static_cast<u64>(le32(&super_[sb::r_blocks_hi])) << 32U : 0U);
        const u64 new_r = static_cast<u64>(static_cast<f64>(old_r) * static_cast<f64>(blocks_) /
                                           static_cast<f64>(std::max<u64>(old_blocks, 1)));
        const auto put64 = [&](usize lo, usize hi, u64 v) {
            put_le32(&super_[lo], static_cast<u32>(v));
            if ((incompat_ & feature::incompat_64bit) != 0) {
                put_le32(&super_[hi], static_cast<u32>(v >> 32U));
            }
        };
        put64(sb::blocks_lo, sb::blocks_hi, blocks_);
        put64(sb::r_blocks_lo, sb::r_blocks_hi, new_r);
        put64(sb::free_blocks_lo, sb::free_blocks_hi, free_blocks);
        put_le32(&super_[sb::inodes_count], groups_ * ipg_);
        put_le32(&super_[sb::free_inodes], static_cast<u32>(free_inodes));
        put_le32(&super_[sb::overhead_clusters], 0);
        if ((compat_ & feature::compat_resize_inode) != 0) {
            put_le16(&super_[sb::reserved_gdt], static_cast<u16>(rsv_));
        }

        // The cached blocks (inode tables, the resize inode), then each copy of the descriptors and superblock.
        for (const auto& [b, data] : cache_) {
            if (auto w = write_at(b * bs_, data); !w.ok()) {
                return w;
            }
        }
        std::vector<u8> table(static_cast<usize>(desc_blocks(groups_)) * bs_, 0);
        std::copy(gdt_.begin(), gdt_.end(), table.begin());
        for (u32 g = 0; g < groups_; ++g) {
            if (!has_super(g)) {
                continue;
            }
            std::vector<u8> copy = super_;
            put_le16(&copy[sb::block_group_nr], static_cast<u16>(g));
            csum_.set_super(copy);
            if (auto w = write_super(g == 0 ? 1024 : group_first(g) * bs_, copy); !w.ok()) {
                return w;
            }
            if (auto w = write_at((group_first(g) + 1) * bs_, table); !w.ok()) {
                return w;
            }
        }
        return {};
    }

    /// Writes the 1024 bytes of a superblock, with a read of the sectors around it when a sector is larger.
    Result<void> write_super(u64 at, std::span<const u8> data) {
        const u32 sector = drive_.sector_size();
        const u64 first = at / sector * sector;
        const u64 end = (at + data.size() + sector - 1) / sector * sector;
        std::vector<u8> buffer(static_cast<usize>(end - first));
        if (first != at || end != at + data.size()) {
            if (auto r = read_at(first, buffer); !r.ok()) {
                return r;
            }
        }
        std::copy(data.begin(), data.end(), buffer.begin() + static_cast<std::ptrdiff_t>(at - first));
        return write_at(first, buffer);
    }

    /// Writes the resize inode again for the groups and the reserved GDT blocks now, as mke2fs makes it: its double
    /// indirect block lists the primary reserved GDT blocks, and each of them lists its copies in the backup groups.
    Result<void> rebuild_resize_inode() {
        auto raw = read_inode(kResizeInode);
        if (!raw.ok()) {
            return raw.error();
        }
        auto& inode = raw.value();
        const u64 dind = le32(&inode[ino::block + 4 * 13]);
        if (dind == 0) {
            return {};
        }
        const u32 apb = bs_ / 4;
        const u32 desc = desc_blocks(groups_);
        std::vector<u32> backups;
        for (u32 g = 1; g < groups_; ++g) {
            if (has_super(g)) {
                backups.push_back(g);
            }
        }
        std::vector<u8> dind_block(bs_, 0);
        std::vector<u8> list(bs_);
        u64 count = 1;
        for (u32 r = 0; r < rsv_; ++r) {
            const u64 primary = first_data_ + 1 + u64{desc} + r;
            put_le32(&dind_block[4 * ((desc + r) % apb)], static_cast<u32>(primary));
            std::fill(list.begin(), list.end(), u8{0});
            for (usize i = 0; i < backups.size() && i < apb; ++i) {
                put_le32(&list[4 * i], static_cast<u32>(primary + u64{backups[i]} * bpg_));
            }
            if (auto w = write_at(primary * bs_, list); !w.ok()) {
                return w;
            }
            count += 1 + std::min<u64>(backups.size(), apb);
        }
        if (auto w = write_at(dind * bs_, dind_block); !w.ok()) {
            return w;
        }
        const u64 sectors = count * (bs_ / 512);
        put_le32(&inode[ino::blocks_lo], static_cast<u32>(sectors));
        put_le16(&inode[ino::blocks_hi], static_cast<u16>(sectors >> 32U));
        return write_inode(kResizeInode, std::move(inode));
    }

    std::vector<u8> super_;
    ext::Checksums csum_;
    u32 bs_{0};
    u32 bpg_{0};
    u32 ipg_{0};
    u32 isz_{0};
    u32 desc_size_{0};
    u32 first_data_{0};
    u32 incompat_{0};
    u32 compat_{0};
    u32 ro_{0};
    u64 blocks_{0};
    u32 groups_{0};
    u32 rsv_{0};
    u32 itb_{0};
    u64 new_blocks_{0};
    std::vector<u8> gdt_;
    ClusterMap inodes_;
    ClusterMap before_;
    std::map<u64, std::vector<u8>> cache_;
    std::vector<u32> dirty_inode_bitmaps_;
};

}  // namespace

/// Finds the ext superblock at byte 1024.
std::unique_ptr<ClusterResizer> make_ext_resizer(RawDrive& drive, u64 offset, u64 bytes, std::span<const u8> head) {
    if (head.size() < 2048) {
        return nullptr;
    }
    auto r = std::make_unique<ExtResizer>(drive, offset, bytes, head.subspan(1024, 1024));
    if (!r->accepts(drive.sector_size())) {
        return nullptr;
    }
    return r;
}

}  // namespace dc::fs::detail
