// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

/// @file
/// The repair mode of the ext checker: the edits of inodes and blocks with their checksums, the bitmaps and the
/// counts, the copies of shared blocks, and the write of the bitmaps, the group descriptors and the superblock at the
/// end of a pass. The changes follow those of e2fsck; the passes that find the damage are in ext_check.cpp and
/// ext_check_dirs.cpp.

#include "ext_checker.hpp"
#include "le_bytes.hpp"

#include <algorithm>
#include <ctime>

namespace dc::fs::detail {

namespace {

namespace sb = ext::sb;
namespace gd = ext::gd;
namespace ino = ext::ino;

/// The root folder.
constexpr u32 kRootInode = 2;
/// The resize inode.
constexpr u32 kResizeInode = 7;
/// The blocks that one copy step reads and writes.
constexpr u64 kCopyStep = 256;

/// Sets or clears a bit of a bitmap.
void put_bit(std::span<u8> bits, u64 index, bool value) noexcept {
    const auto mask = static_cast<u8>(1U << (index % 8));
    u8& byte = bits[static_cast<usize>(index / 8)];
    byte = value ? static_cast<u8>(byte | mask) : static_cast<u8>(byte & ~mask);
}

/// Reads a bit of a bitmap.
bool get_bit(std::span<const u8> bits, u64 index) noexcept {
    return ((bits[static_cast<usize>(index / 8)] >> (index % 8)) & 1U) != 0;
}

}  // namespace

/// Makes the checker for repair_volume().
std::unique_ptr<VolumeChecker> make_ext_checker(BlockSource& source, const CheckOptions& options) {
    return std::make_unique<ExtChecker>(source, options);
}

/// The table of the group of the inode, and its place in the table.
u64 ExtChecker::inode_offset(u32 number) const noexcept {
    return block_offset(desc_block((number - 1) / ipg_, gd::inode_table_lo)) + u64{(number - 1) % ipg_} * isz_;
}

/// Reads through the cache of changes, so that two edits of one inode in a pass build on each other.
void ExtChecker::edit_inode(u32 number, const std::function<void(std::span<u8>)>& change) {
    std::vector<u8> bytes(isz_);
    const u64 at = inode_offset(number);
    if (!read(at, bytes).ok()) {
        return;
    }
    change(bytes);
    csum_->set_inode(bytes, number);
    (void)patch(at, bytes);
}

/// The checksum of the block depends on its kind; an indirect block has none.
void ExtChecker::edit_block(u64 block, BlockKind kind, u32 seed, const std::function<void(std::span<u8>)>& change) {
    std::vector<u8> bytes(bs_);
    if (!block_valid(block) || !read(block_offset(block), bytes).ok()) {
        return;
    }
    change(bytes);
    switch (kind) {
        case BlockKind::extent: csum_->set_extent_block(bytes, seed); break;
        case BlockKind::directory: csum_->set_dir_block(bytes, seed); break;
        case BlockKind::xattr: csum_->set_xattr_block(bytes, block); break;
        case BlockKind::plain: break;
    }
    (void)patch(block_offset(block), bytes);
}

/// Edits the inode or the block of the slot, from the byte of the slot.
void ExtChecker::edit_slot(const Slot& slot, const std::function<void(std::span<u8>)>& change) {
    const auto from = [&](std::span<u8> b) { change(b.subspan(slot.at)); };
    switch (slot.holder) {
        case Holder::inode: edit_inode(static_cast<u32>(slot.id), from); break;
        case Holder::extent_block: edit_block(slot.id, BlockKind::extent, slot.seed, from); break;
        case Holder::indirect_block: edit_block(slot.id, BlockKind::plain, 0, from); break;
    }
}

/// Keeps the entries that stay in their order, then clears the entries after them. A root that loses all its entries
/// becomes a leaf, as the root of an empty file.
void ExtChecker::drop_extents(const Slot& node, const std::vector<usize>& entries) {
    edit_slot(node, [&](std::span<u8> b) {
        const usize count = le16(&b[2]);
        usize kept = 0;
        for (usize i = 0; i < count; ++i) {
            if (std::find(entries.begin(), entries.end(), i) != entries.end()) {
                continue;
            }
            if (kept != i) {
                std::copy_n(&b[12 + 12 * i], 12, &b[12 + 12 * kept]);
            }
            ++kept;
        }
        std::fill(&b[12 + 12 * kept], &b[12 + 12 * count], u8{0});
        put_le16(&b[2], static_cast<u16>(kept));
        if (kept == 0 && node.holder == Holder::inode) {
            put_le16(&b[6], 0);
        }
    });
}

/// e2fsck sets the time of the delete as well, which tells the system that the inode is free.
void ExtChecker::clear_inode(u32 number, std::string_view code, const std::string& why) {
    const auto now = static_cast<u32>(std::time(nullptr));
    edit_inode(number, [now](std::span<u8> b) {
        put_le16(&b[ino::links_count], 0);
        put_le32(&b[ino::dtime], now == 0 ? 1U : now);
    });
    mark_inode(number, false);
    facts_[number].links = 0;
    fix(code, "Cleared inode " + std::to_string(number) + ": " + why, inode_offset(number));
}

/// The bitmap and the descriptor of the group are written at the end of the pass.
void ExtChecker::mark_inode(u32 number, bool used) {
    if (number == 0 || number > inodes_) {
        return;
    }
    put_bit(inode_bitmap_, number - 1, used);
    facts_[number].in_bitmap = used;
    const u32 g = (number - 1) / ipg_;
    inode_bitmap_dirty_[g] = true;
    group_dirty_[g] = true;
}

/// Marks the groups of the blocks as changed.
void ExtChecker::mark_blocks(u64 first, u64 count, bool used) {
    for (u64 b = first; b < first + count && b < blocks_; ++b) {
        put_bit(block_bitmap_, b, used);
    }
    for (u64 b = first; b < first + count && b < blocks_; b += bpg_ - ((b - first_data_) % bpg_)) {
        const auto g = static_cast<u32>((b - first_data_) / bpg_);
        block_bitmap_dirty_[g] = true;
        group_dirty_[g] = true;
    }
}

/// Finds the inode that the repair can move, and copies each of its references to these blocks once. An inode that
/// uses the blocks twice keeps its first reference.
void ExtChecker::on_shared(u64 first_owner, u64 second_owner, u64 first, u64 count) {
    const auto movable = [&](u64 owner) { return owner < kXattrOwner && (owner >= first_ino_ || owner == kRootInode); };
    const u64 victim = movable(second_owner) ? second_owner : movable(first_owner) ? first_owner : 0;
    if (victim == 0) {
        return;
    }
    if (refs_by_owner_.empty()) {
        // The first shared range indexes the references by inode, so that each range reads only its inode.
        for (usize i = 0; i < block_refs_.size(); ++i) {
            refs_by_owner_[block_refs_[i].owner].push_back(i);
        }
    }
    const auto it = refs_by_owner_.find(static_cast<u32>(victim));
    if (it == refs_by_owner_.end()) {
        return;
    }
    // An inode that uses blocks twice keeps its first reference to them; e2fsck copies the others too.
    bool keep_first = first_owner == second_owner;
    for (const usize index : it->second) {
        const BlockRef& ref = block_refs_[index];
        if (ref.start >= first + count || ref.start + ref.count <= first) {
            continue;
        }
        if (keep_first) {
            keep_first = false;
            continue;
        }
        const u64 key = (ref.slot.id << 16U) ^ (u64{ref.slot.at} << 2U) ^ static_cast<u64>(ref.slot.holder);
        if (copied_.insert(key).second) {
            (void)copy_blocks(ref);
        }
    }
}

/// The blocks that the repair took for copies are not lost: they are not in the ledger of this pass.
void ExtChecker::on_lost(u64 first, u64 count) {
    if (rescan_) {
        return;  // Inodes that pass 1 did not read may use these blocks: the next pass knows.
    }
    u64 at = first;
    const u64 end = first + count;
    const auto free_run = [&](u64 from, u64 to) {
        if (from < to) {
            mark_blocks(from, to - from, false);
            fix("bitmap-lost",
                "Freed " + std::to_string(to - from) + " blocks from block " + std::to_string(from) +
                    " that no file uses",
                block_offset(from));
        }
    };
    for (const auto& a : allocated_) {
        if (a.first >= end || a.first + a.count <= at) {
            continue;
        }
        free_run(at, std::max(at, a.first));
        at = std::max(at, a.first + a.count);
    }
    free_run(at, end);
}

/// Sets the bits; the counts of pass 5 come from the bitmap after this.
void ExtChecker::on_free_in_use(u64 first, u64 count) {
    mark_blocks(first, count, true);
    fix("bitmap-free-in-use",
        "Marked " + std::to_string(count) + " blocks from block " + std::to_string(first) + " as used",
        block_offset(first));
}

/// Walks the free runs of the bitmap and skips the blocks of the ledger, which a file uses while the bitmap gives
/// them as free.
std::optional<u64> ExtChecker::allocate(u64 count) {
    const auto& used = ledger_.used();
    std::optional<u64> found;
    for_each_bit_run(block_bitmap_, first_data_, blocks_, false, [&](u64 from, u64 length) {
        if (found) {
            return;
        }
        u64 at = from;
        const u64 end = from + length;
        auto it = std::lower_bound(used.begin(), used.end(), at,
                                   [](const LedgerExtent& e, u64 v) { return e.first + e.count <= v; });
        while (at + count <= end) {
            if (it == used.end() || it->first >= at + count) {
                found = at;
                return;
            }
            at = std::max(at, it->first + it->count);
            ++it;
        }
    });
    if (found) {
        mark_blocks(*found, count, true);
        allocated_.push_back({*found, count, 0});
        std::sort(allocated_.begin(), allocated_.end(),
                  [](const LedgerExtent& a, const LedgerExtent& b) { return a.first < b.first; });
    }
    return found;
}

/// Copies in steps of kCopyStep blocks through the cache of changes, then writes the new block number in the field of
/// the reference: an extent, an extent index or a block pointer.
bool ExtChecker::copy_blocks(const BlockRef& ref) {
    const auto to = allocate(ref.count);
    if (!to) {
        return false;
    }
    std::vector<u8> bytes;
    for (u64 done = 0; done < ref.count; done += kCopyStep) {
        const u64 n = std::min(kCopyStep, ref.count - done);
        bytes.resize(static_cast<usize>(n * bs_));
        if (!read(block_offset(ref.start + done), bytes).ok() || !patch(block_offset(*to + done), bytes).ok()) {
            return false;
        }
    }
    const u64 target = *to;
    edit_slot(ref.slot, [&](std::span<u8> b) {
        switch (ref.shape) {
            case Shape::leaf:
                put_le16(&b[6], static_cast<u16>(target >> 32U));
                put_le32(&b[8], static_cast<u32>(target));
                break;
            case Shape::index:
                put_le32(&b[4], static_cast<u32>(target));
                put_le16(&b[8], static_cast<u16>(target >> 32U));
                break;
            case Shape::pointer: put_le32(&b[0], static_cast<u32>(target)); break;
        }
    });
    fix("cross-link",
        "Copied " + std::to_string(ref.count) + " blocks of " + describe(ref.owner) + " from block " +
            std::to_string(ref.start) + " to block " + std::to_string(target) + ", so that it has its own copy",
        block_offset(ref.start));
    return true;
}

/// The old double indirect block is free after pass 5 (it is not in the ledger), so a new one comes from the free
/// blocks. Each reserved GDT block gets the list of its copies.
void ExtChecker::rebuild_resize_inode() {
    const auto dind = allocate(1);
    if (!dind) {
        return;
    }
    const auto layout = resize_layout();
    u64 count = 1;
    edit_block(*dind, BlockKind::plain, 0, [&](std::span<u8> b) {
        std::fill(b.begin(), b.end(), u8{0});
        for (const auto& r : layout) {
            put_le32(&b[4 * usize{r.slot}], static_cast<u32>(r.primary));
        }
    });
    for (const auto& r : layout) {
        edit_block(r.primary, BlockKind::plain, 0, [&](std::span<u8> b) {
            std::fill(b.begin(), b.end(), u8{0});
            for (usize k = 0; k < r.backups.size(); ++k) {
                put_le32(&b[4 * k], static_cast<u32>(r.backups[k]));
            }
        });
        count += 1 + r.backups.size();
    }
    const u64 per_block = bs_ / 4;
    const u64 size = (per_block * per_block + per_block + 12) * bs_;
    const u64 sectors = count * (bs_ / 512);
    const auto now = static_cast<u32>(std::time(nullptr));
    const u64 block = *dind;
    edit_inode(kResizeInode, [&](std::span<u8> b) {
        std::fill(b.begin(), b.end(), u8{0});
        put_le16(&b[ino::mode], 0x8180);  // A regular file, read and write for the owner.
        put_le16(&b[ino::links_count], 1);
        put_le32(&b[ino::size_lo], static_cast<u32>(size));
        put_le32(&b[ino::size_high], static_cast<u32>(size >> 32U));
        put_le32(&b[ino::blocks_lo], static_cast<u32>(sectors));
        put_le32(&b[0x08], now);  // atime
        put_le32(&b[0x0C], now);  // ctime
        put_le32(&b[0x10], now);  // mtime
        put_le32(&b[ino::block + 4 * 13], static_cast<u32>(block));
        if (b.size() > 128) {
            put_le16(&b[ino::extra_isize], static_cast<u16>(std::min<usize>(32, b.size() - 128)));
        }
    });
    fix("resize-inode",
        "Wrote the resize inode (inode 7) again with the double indirect block " + std::to_string(block),
        inode_offset(kResizeInode));
}

/// A group with BLOCK_UNINIT or INODE_UNINIT gets a whole bitmap and loses the flag. The bits past the end of the
/// group are set, as mke2fs sets them.
void ExtChecker::write_metadata() {
    std::vector<u8> block(bs_);
    const auto bitmap_csum = [&](u32 g, usize lo, usize hi, usize bytes) {
        if (!csum_->metadata()) {
            return;
        }
        const u32 c = csum_->bitmap(std::span<const u8>(block).first(bytes));
        u8* d = &gdt_[usize{g} * desc_size_];
        put_le16(d + lo, static_cast<u16>(c));
        if (desc_size_ >= 64) {
            put_le16(d + hi, static_cast<u16>(c >> 16U));
        }
    };
    const auto write_bitmap = [&](u32 g, usize field, u16 uninit, u64 bits, const auto& bit_of) {
        const u64 at = desc_block(g, field);
        u8* d = &gdt_[usize{g} * desc_size_];
        const bool fresh = csum_->groups() && (le16(d + gd::flags) & uninit) != 0;
        if (fresh) {
            std::fill(block.begin(), block.end(), u8{0});
        } else if (!read(block_offset(at), block).ok()) {
            return false;
        }
        for (u64 i = 0; i < u64{bs_} * 8; ++i) {
            put_bit(block, i, i < bits ? bit_of(i) : true);
        }
        if (fresh) {
            put_le16(d + gd::flags, static_cast<u16>(le16(d + gd::flags) & ~uninit));
        }
        (void)patch(block_offset(at), block);
        group_dirty_[g] = true;
        return true;
    };
    for (u32 g = 0; g < groups_; ++g) {
        if (!group_ok_[g]) {
            continue;
        }
        if (block_bitmap_dirty_[g]) {
            const u64 first = group_first(g);
            if (write_bitmap(g, gd::block_bitmap_lo, gd::block_uninit, group_len(g),
                             [&](u64 i) { return get_bit(block_bitmap_, first + i); })) {
                bitmap_csum(g, gd::block_bitmap_csum_lo, gd::block_bitmap_csum_hi, bpg_ / 8);
            }
        }
        if (inode_bitmap_dirty_[g]) {
            const u64 first = u64{g} * ipg_;
            const u64 bits = std::min<u64>(ipg_, inodes_ - first);
            if (write_bitmap(g, gd::inode_bitmap_lo, gd::inode_uninit, bits,
                             [&](u64 i) { return get_bit(inode_bitmap_, first + i); })) {
                bitmap_csum(g, gd::inode_bitmap_csum_lo, gd::inode_bitmap_csum_hi, ipg_ / 8);
            }
        }
        if (group_dirty_[g]) {
            std::span<u8> desc(&gdt_[usize{g} * desc_size_], desc_size_);
            csum_->set_group(desc, g);
            (void)patch(block_offset(u64{first_data_} + 1) + u64{g} * desc_size_, desc);
        }
    }
    if (super_dirty_) {
        csum_->set_super(super_);
        (void)patch(1024, super_);
    }
}

}  // namespace dc::fs::detail
