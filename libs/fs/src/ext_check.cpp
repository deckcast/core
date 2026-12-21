// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

/// @file
/// The ext2, ext3 and ext4 checker (check_ext()): the superblock, the group descriptors and bitmaps, pass 1 over the
/// inodes, the journal and pass 5 over the bitmaps and the counts. The offsets and the rules come from the ext4 disk
/// layout of the Linux kernel documentation; the passes follow e2fsck.

#include "ext_checker.hpp"
#include "le_bytes.hpp"
#include "report_text.hpp"

#include <algorithm>
#include <array>
#include <cstring>

namespace dc::fs {

namespace detail {

namespace {

namespace sb = ext::sb;
namespace gd = ext::gd;
namespace ino = ext::ino;
namespace feature = ext::feature;

/// The reserved inodes that the checker knows.
constexpr u32 kBadBlocksInode = 1;
constexpr u32 kRootInode = 2;
constexpr u32 kResizeInode = 7;
constexpr u32 kUserQuotaInode = 3;
constexpr u32 kGroupQuotaInode = 4;
constexpr u32 kJournalInode = 8;
/// The file types of the mode.
constexpr u16 kTypeDir = 0x4000;
constexpr u16 kTypeFile = 0x8000;
constexpr u16 kTypeLink = 0xA000;
/// The magic number of the journal superblock (big-endian).
constexpr u32 kJournalMagic = 0xC03B3998;
/// The deepest extent tree.
constexpr u32 kMaxExtentDepth = 5;
/// The incompatible features that the checker knows.
constexpr u32 kKnownIncompat = feature::incompat_filetype | feature::incompat_recover | feature::incompat_extents |
                               feature::incompat_64bit | feature::incompat_mmp | feature::incompat_flex_bg |
                               feature::incompat_csum_seed | feature::incompat_largedir |
                               feature::incompat_inline_data | feature::incompat_encrypt | feature::incompat_casefold;

/// Tells if a mode has one of the seven file types.
bool type_valid(u16 type) noexcept {
    return type == 0x1000 || type == 0x2000 || type == kTypeDir || type == 0x6000 || type == kTypeFile ||
           type == kTypeLink || type == 0xC000;
}

}  // namespace

// ----- Helpers -----

/// The high half is in descriptors of 64 bytes.
u64 ExtChecker::desc_block(u32 g, usize lo) const noexcept {
    const u8* d = &gdt_[usize{g} * desc_size_];
    u64 v = le32(d + lo);
    if (desc_size_ >= 64) {
        v |= static_cast<u64>(le32(d + lo + 0x20)) << 32U;
    }
    return v;
}

/// The high half is in descriptors of 64 bytes.
u32 ExtChecker::desc_count(u32 g, usize lo, usize hi) const noexcept {
    const u8* d = &gdt_[usize{g} * desc_size_];
    u32 v = le16(d + lo);
    if (desc_size_ >= 64) {
        v |= static_cast<u32>(le16(d + hi)) << 16U;
    }
    return v;
}

/// Reads the flags field.
u16 ExtChecker::group_flags(u32 g) const noexcept {
    return le16(&gdt_[usize{g} * desc_size_ + gd::flags]);
}

/// Without group checksums, every inode of the table is initialized.
u32 ExtChecker::initialized_inodes(u32 g) const noexcept {
    if (!csum_->groups()) {
        return ipg_;
    }
    if ((group_flags(g) & gd::inode_uninit) != 0) {
        return 0;
    }
    return ipg_ - std::min(ipg_, desc_count(g, gd::itable_unused_lo, gd::itable_unused_hi));
}

/// Bit number - 1 of the bitmap.
bool ExtChecker::inode_marked(u32 number) const noexcept {
    const u32 i = number - 1;
    return number != 0 && number <= inodes_ && ((inode_bitmap_[i / 8] >> (i % 8)) & 1U) != 0;
}

/// Walks up the parents that pass 2 found, at most 64 levels.
std::string ExtChecker::describe(u64 owner) const {
    if (owner >= kXattrOwner) {
        return "the extended attribute block " + std::to_string(owner - kXattrOwner);
    }
    const auto number = static_cast<u32>(owner);
    std::string path;
    u32 at = number;
    for (int depth = 0; depth < 64 && at != kRootInode; ++depth) {
        const auto it = names_.find(at);
        if (it == names_.end()) {
            return "inode " + std::to_string(number) + (path.empty() ? "" : " (\"..." + path + "\")");
        }
        path = "/" + it->second.second + path;
        at = it->second.first;
    }
    return "inode " + std::to_string(number) + " (\"" + (path.empty() ? "/" : path) + "\")";
}

// ----- The passes -----

/// Runs the passes in the order of e2fsck.
Result<void> ExtChecker::check() {
    if (auto r = check_super(); !r.ok()) {
        return r;
    }
    if (auto r = check_groups(); !r.ok()) {
        return r;
    }
    if (auto r = load_bitmaps(); !r.ok()) {
        return r;
    }
    if (auto r = load_orphans(); !r.ok()) {
        return r;
    }
    progress(0.05);
    if (auto r = scan_inodes(); !r.ok() || stopped()) {
        return r;
    }
    check_journal();
    check_directories();
    if (stopped()) {
        return {};
    }
    progress(0.9);
    check_tree();
    check_links();
    check_counts();
    if (repairing()) {
        write_metadata();
    }
    return {};
}

/// Reads 1024 bytes at byte 1024, checks the magic and the sizes, then the checksum, the state and the features.
Result<void> ExtChecker::check_super() {
    super_.resize(1024);
    if (auto r = read(1024, super_); !r.ok()) {
        return r;
    }
    if (le16(&super_[sb::magic]) != 0xEF53 || le32(&super_[sb::log_block_size]) > 6) {
        return fail(ErrorCode::parse, "No ext superblock: the magic number is not EF53h");
    }
    csum_.emplace(super_);
    bs_ = 1024U << le32(&super_[sb::log_block_size]);
    bpg_ = le32(&super_[sb::blocks_per_group]);
    ipg_ = le32(&super_[sb::inodes_per_group]);
    first_data_ = le32(&super_[sb::first_data_block]);
    const bool dynamic = le32(&super_[sb::rev_level]) != 0;
    isz_ = dynamic ? le16(&super_[sb::inode_size]) : 128U;
    first_ino_ = dynamic ? le32(&super_[sb::first_ino]) : 11U;
    incompat_ = le32(&super_[sb::feature_incompat]);
    compat_ = le32(&super_[sb::feature_compat]);
    ro_ = le32(&super_[sb::feature_ro_compat]);
    desc_size_ = (incompat_ & feature::incompat_64bit) != 0 ? le16(&super_[sb::desc_size]) : 32U;
    blocks_ = le32(&super_[sb::blocks_lo]);
    if ((incompat_ & feature::incompat_64bit) != 0) {
        blocks_ |= static_cast<u64>(le32(&super_[sb::blocks_hi])) << 32U;
    }
    inodes_ = le32(&super_[sb::inodes_count]);
    if (bpg_ == 0 || bpg_ > bs_ * 8 || ipg_ == 0 || ipg_ > bs_ * 8 || isz_ < 128 || isz_ > bs_ ||
        (isz_ & (isz_ - 1)) != 0 || desc_size_ < 32 || desc_size_ > 1024 || (desc_size_ & (desc_size_ - 1)) != 0 ||
        blocks_ <= first_data_ || first_data_ > 1 || first_ino_ < 3 || inodes_ == 0) {
        return fail(ErrorCode::parse, "The ext superblock has sizes that are not valid");
    }
    groups_ = static_cast<u32>((blocks_ - first_data_ + bpg_ - 1) / bpg_);
    if (u64{groups_} * ipg_ < inodes_ || u64{groups_} * desc_size_ > options().max_metadata_bytes) {
        return fail(ErrorCode::parse, "The ext superblock has counts of groups and inodes that do not agree");
    }
    if ((ro_ & feature::ro_bigalloc) != 0 || (incompat_ & feature::incompat_meta_bg) != 0) {
        return fail(ErrorCode::unsupported, "The check does not know ext volumes with bigalloc or meta_bg");
    }
    itb_ = static_cast<u32>((u64{ipg_} * isz_ + bs_ - 1) / bs_);
    report_.file_system =
        (incompat_ & (feature::incompat_extents | feature::incompat_64bit | feature::incompat_flex_bg)) != 0 ||
                (ro_ & (feature::ro_huge_file | feature::ro_metadata_csum)) != 0
            ? "ext4"
        : (compat_ & feature::compat_has_journal) != 0 ? "ext3"
                                                       : "ext2";
    report_.version = "revision " + std::to_string(le32(&super_[sb::rev_level]));
    std::string label(reinterpret_cast<const char*>(&super_[sb::volume_name]), 16);
    label.resize(std::strlen(label.c_str()));
    report_.label = label;
    report_.stats.records = inodes_;
    report_.stats.cluster_bytes = bs_;

    for (usize i = 0; i < hash_seed_.size(); ++i) {
        hash_seed_[i] = le32(&super_[sb::hash_seed + 4 * i]);
    }
    hash_unsigned_ = (le32(&super_[sb::flags]) & 2U) != 0 ? ext::dx::unsigned_offset : 0U;
    if (repairing() && ((incompat_ & feature::incompat_recover) != 0 || (incompat_ & ~kKnownIncompat) != 0)) {
        return fail(ErrorCode::unsupported,
                    (incompat_ & feature::incompat_recover) != 0
                        ? "The journal has changes that are not on the volume. Mount the volume once, or let e2fsck "
                          "replay the journal, before the repair"
                        : "The volume has features that the repair does not know");
    }
    if (csum_->metadata()) {
        auto copy = super_;
        csum_->set_super(copy);
        if (copy != super_) {
            add(FindingLevel::problem, "super-checksum", "The checksum of the superblock does not agree with it",
                1024 + sb::checksum);
            if (repairing()) {
                super_dirty_ = true;
                fix("super-checksum", "Set the checksum of the superblock", 1024 + sb::checksum);
            }
        }
    }
    if (blocks_ * bs_ > source_bytes()) {
        add(FindingLevel::problem, "boot-size",
            "The superblock gives " + std::to_string(blocks_ * bs_) + " bytes, but the source has only " +
                std::to_string(source_bytes()) + " bytes: the end of the volume is missing",
            1024 + sb::blocks_lo);
    }
    const u16 state = le16(&super_[sb::state]);
    if ((state & 1U) == 0) {
        add(FindingLevel::warning, "volume-dirty", "The volume was not unmounted correctly (the state is not clean)",
            1024 + sb::state);
    }
    if ((state & 2U) != 0) {
        add(FindingLevel::warning, "volume-errors", "The system found errors on the volume (the state has errors)",
            1024 + sb::state);
    }
    if (repairing() && (state & 3U) != 1U) {
        put_le16(&super_[sb::state], static_cast<u16>((state | 1U) & ~2U));
        super_dirty_ = true;
        fix((state & 1U) == 0 ? "volume-dirty" : "volume-errors", "Set the state of the volume to clean",
            1024 + sb::state);
    }
    if ((incompat_ & feature::incompat_recover) != 0) {
        add(FindingLevel::warning, "journal-needs-recovery",
            "The journal has changes that are not written to the volume: a mount or e2fsck writes them",
            1024 + sb::feature_incompat);
    }
    if ((incompat_ & ~kKnownIncompat) != 0) {
        add(FindingLevel::warning, "feature-unknown",
            "The volume has incompatible features that the check does not know (" +
                hex(incompat_ & ~kKnownIncompat, 8) + "h)",
            1024 + sb::feature_incompat);
    }
    return {};
}

/// Reads the descriptor blocks after the superblock, then checks each descriptor and adds the structures.
Result<void> ExtChecker::check_groups() {
    const u32 dpb = bs_ / desc_size_;
    const u32 gdt_blocks = (groups_ + dpb - 1) / dpb;
    gdt_blocks_ = gdt_blocks;
    const u32 rsv = (compat_ & feature::compat_resize_inode) != 0 ? le16(&super_[sb::reserved_gdt]) : 0U;
    gdt_.resize(usize{gdt_blocks} * bs_);
    if (auto r = read(block_offset(u64{first_data_} + 1), gdt_); !r.ok()) {
        return r;
    }
    gdt_.resize(usize{groups_} * desc_size_);
    group_ok_.assign(groups_, true);
    if (repairing()) {
        block_bitmap_dirty_.assign(groups_, false);
        inode_bitmap_dirty_.assign(groups_, false);
        group_dirty_.assign(groups_, false);
    }
    if (first_data_ != 0) {
        reserved_.push_back({0, first_data_, 0});
    }
    for (u32 g = 0; g < groups_; ++g) {
        const u64 desc_at = block_offset(u64{first_data_} + 1) + u64{g} * desc_size_;
        if (csum_->groups()) {
            std::vector<u8> copy(gdt_.begin() + static_cast<std::ptrdiff_t>(usize{g} * desc_size_),
                                 gdt_.begin() + static_cast<std::ptrdiff_t>((usize{g} + 1) * desc_size_));
            const u16 stored = le16(&copy[gd::checksum]);
            csum_->set_group(copy, g);
            if (le16(&copy[gd::checksum]) != stored) {
                add(FindingLevel::problem, "group-checksum",
                    "The descriptor of group " + std::to_string(g) + " has a checksum that does not agree with it",
                    desc_at + gd::checksum);
                if (repairing()) {
                    group_dirty_[g] = true;
                    fix("group-checksum", "Set the checksum of the descriptor of group " + std::to_string(g),
                        desc_at + gd::checksum);
                }
            }
        }
        if (ext::group_has_super(g, super_)) {
            reserved_.push_back({group_first(g), u64{1} + gdt_blocks + rsv, 0});
        }
        const u64 bb = desc_block(g, gd::block_bitmap_lo);
        const u64 ib = desc_block(g, gd::inode_bitmap_lo);
        const u64 it = desc_block(g, gd::inode_table_lo);
        const bool flex = (incompat_ & feature::incompat_flex_bg) != 0;
        const auto inside = [&](u64 b, u64 n) {
            if (!block_valid(b) || b + n > blocks_) {
                return false;
            }
            return flex || (b >= group_first(g) && b + n <= group_first(g) + group_len(g));
        };
        if (!inside(bb, 1) || !inside(ib, 1) || !inside(it, itb_)) {
            group_ok_[g] = false;
            add(FindingLevel::problem, "group-location",
                "Group " + std::to_string(g) + " has a block bitmap, an inode bitmap or an inode table outside " +
                    (flex ? "the volume" : "the group"),
                desc_at);
            continue;
        }
        reserved_.push_back({bb, 1, 0});
        reserved_.push_back({ib, 1, 0});
        reserved_.push_back({it, itb_, 0});
    }
    if (const u64 mmp = le64(&super_[sb::mmp_block]); (incompat_ & feature::incompat_mmp) != 0 && block_valid(mmp)) {
        reserved_.push_back({mmp, 1, 0});
    }
    return {};
}

/// Reads each bitmap block that is on the disk; a group with BLOCK_UNINIT gets the bits of its structures.
Result<void> ExtChecker::load_bitmaps() {
    block_bitmap_.assign(static_cast<usize>((blocks_ + 7) / 8), 0);
    inode_bitmap_.assign((usize{inodes_} + 7) / 8, 0);
    std::vector<u8> block(bs_);
    const auto set_bits = [&](u64 first, u64 count) {
        for (u64 b = first; b < first + count && b < blocks_; ++b) {
            block_bitmap_[static_cast<usize>(b / 8)] |= static_cast<u8>(1U << (b % 8));
        }
    };
    set_bits(0, first_data_);
    for (u32 g = 0; g < groups_; ++g) {
        if (!group_ok_[g]) {
            continue;
        }
        const u64 first = group_first(g);
        const u64 len = group_len(g);
        if (csum_->groups() && (group_flags(g) & gd::block_uninit) != 0) {
            // The structures of the group (and those of other groups that flex_bg puts here) are in use.
            for (const auto& r : reserved_) {
                const u64 a = std::max(r.first, first);
                const u64 b = std::min(r.first + r.count, first + len);
                if (a < b) {
                    set_bits(a, b - a);
                }
            }
        } else {
            const u64 at = desc_block(g, gd::block_bitmap_lo);
            if (!read(block_offset(at), block).ok()) {
                add(FindingLevel::problem, "bitmap-read",
                    "The block bitmap of group " + std::to_string(g) + " cannot be read", block_offset(at));
                group_ok_[g] = false;
                continue;
            }
            if (csum_->metadata()) {
                u32 stored = le16(&gdt_[usize{g} * desc_size_ + gd::block_bitmap_csum_lo]);
                u32 actual = csum_->bitmap(std::span<const u8>(block).first(bpg_ / 8));
                if (desc_size_ >= 64) {
                    stored |= u32{le16(&gdt_[usize{g} * desc_size_ + gd::block_bitmap_csum_hi])} << 16U;
                } else {
                    actual &= 0xFFFFU;
                }
                if (stored != actual) {
                    add(FindingLevel::problem, "bitmap-checksum",
                        "The block bitmap of group " + std::to_string(g) + " has a checksum that does not agree",
                        block_offset(at));
                    if (repairing()) {
                        block_bitmap_dirty_[g] = true;
                        fix("bitmap-checksum", "Set the checksum of the block bitmap of group " + std::to_string(g),
                            block_offset(at));
                    }
                }
            }
            for_each_bit_run(block, 0, len, true, [&](u64 from, u64 count) { set_bits(first + from, count); });
            check_padding(g, block, len, true);
        }
    }
    for (u32 g = 0; g < groups_; ++g) {
        if (!group_ok_[g] || (csum_->groups() && (group_flags(g) & gd::inode_uninit) != 0)) {
            continue;
        }
        const u64 at = desc_block(g, gd::inode_bitmap_lo);
        if (!read(block_offset(at), block).ok()) {
            add(FindingLevel::problem, "bitmap-read",
                "The inode bitmap of group " + std::to_string(g) + " cannot be read", block_offset(at));
            continue;
        }
        if (csum_->metadata()) {
            u32 stored = le16(&gdt_[usize{g} * desc_size_ + gd::inode_bitmap_csum_lo]);
            u32 actual = csum_->bitmap(std::span<const u8>(block).first(ipg_ / 8));
            if (desc_size_ >= 64) {
                stored |= u32{le16(&gdt_[usize{g} * desc_size_ + gd::inode_bitmap_csum_hi])} << 16U;
            } else {
                actual &= 0xFFFFU;
            }
            if (stored != actual) {
                add(FindingLevel::problem, "bitmap-checksum",
                    "The inode bitmap of group " + std::to_string(g) + " has a checksum that does not agree",
                    block_offset(at));
                if (repairing()) {
                    inode_bitmap_dirty_[g] = true;
                    fix("bitmap-checksum", "Set the checksum of the inode bitmap of group " + std::to_string(g),
                        block_offset(at));
                }
            }
        }
        for (u32 i = 0; i < ipg_ && u64{g} * ipg_ + i < inodes_; ++i) {
            if (((block[i / 8] >> (i % 8)) & 1U) != 0) {
                const u32 n = g * ipg_ + i;
                inode_bitmap_[n / 8] |= static_cast<u8>(1U << (n % 8));
            }
        }
        check_padding(g, block, ipg_, false);
    }
    return {};
}

/// mke2fs sets the bits after the last block or inode of a group up to the end of the bitmap block; e2fsck asks for
/// them.
void ExtChecker::check_padding(u32 g, std::span<const u8> block, u64 bits, bool blocks) {
    bool clear = false;
    for_each_bit_run(block, bits, u64{bs_} * 8, false, [&](u64, u64) { clear = true; });
    if (!clear) {
        return;
    }
    const std::string what = blocks ? "block" : "inode";
    const u64 at = block_offset(desc_block(g, blocks ? gd::block_bitmap_lo : gd::inode_bitmap_lo));
    add(FindingLevel::warning, "bitmap-padding",
        "The " + what + " bitmap of group " + std::to_string(g) + " has clear bits after its last " + what, at);
    if (repairing()) {
        (blocks ? block_bitmap_dirty_ : inode_bitmap_dirty_)[g] = true;
        fix("bitmap-padding",
            "Set the bits after the last " + what + " of the " + what + " bitmap of group " + std::to_string(g), at);
    }
}

/// Follows s_last_orphan through the dtime field of each inode, at most once around.
Result<void> ExtChecker::load_orphans() {
    u32 at = le32(&super_[sb::last_orphan]);
    std::vector<u8> raw(isz_);
    while (at != 0 && orphans_.size() < inodes_) {
        if (at > inodes_ || !orphans_.insert(at).second) {
            add(FindingLevel::problem, "orphan-list",
                "The orphan list of the superblock names inode " + std::to_string(at) +
                    ", which is not valid or comes twice",
                1024 + sb::last_orphan);
            if (repairing()) {
                // e2fsck clears a list that is not valid; pass 4 then finds the inodes without links.
                put_le32(&super_[sb::last_orphan], 0);
                super_dirty_ = true;
                orphans_.clear();
                fix("orphan-list", "Cleared the orphan list of the superblock", 1024 + sb::last_orphan);
            }
            break;
        }
        const u32 g = (at - 1) / ipg_;
        if (!group_ok_[g]) {
            break;
        }
        const u64 place = block_offset(desc_block(g, gd::inode_table_lo)) + u64{(at - 1) % ipg_} * isz_;
        if (!read(place, raw).ok()) {
            break;
        }
        at = le32(&raw[ino::dtime]);
    }
    if (!orphans_.empty()) {
        add(FindingLevel::info, "orphan-pending",
            std::to_string(orphans_.size()) +
                " inodes are on the orphan list: they were deleted or cut while open, "
                "and the next mount finishes that",
            1024 + sb::last_orphan);
    }
    return {};
}

/// Reads the initialized part of each inode table in one read and checks each inode.
Result<void> ExtChecker::scan_inodes() {
    facts_.assign(usize{inodes_} + 1, InodeFacts{});
    refs_.assign(usize{inodes_} + 1, 0);
    std::vector<u8> table;
    for (u32 g = 0; g < groups_; ++g) {
        if (stopped()) {
            return {};
        }
        progress(0.05 + 0.55 * static_cast<f64>(g) / groups_);
        const u32 count =
            group_ok_[g] ? static_cast<u32>(std::min<u64>(initialized_inodes(g), inodes_ - u64{g} * ipg_)) : 0;
        if (count == 0) {
            continue;
        }
        table.resize(usize{count} * isz_);
        const u64 at = block_offset(desc_block(g, gd::inode_table_lo));
        if (!read(at, table).ok()) {
            add(FindingLevel::problem, "inode-table-read",
                "The inode table of group " + std::to_string(g) + " cannot be read", at);
            continue;
        }
        for (u32 i = 0; i < count; ++i) {
            check_inode(g * ipg_ + i + 1, std::span<const u8>(table).subspan(usize{i} * isz_, isz_));
        }
    }
    for (const auto& [block, count] : xattr_refs_) {
        std::array<u8, 8> head{};
        if (read(block_offset(block), head).ok() && le32(head.data()) == ext::kXattrMagic &&
            le32(head.data() + 4) != count) {
            add(FindingLevel::warning, "xattr-refcount",
                "The extended attribute block " + std::to_string(block) + " gives " +
                    std::to_string(le32(head.data() + 4)) + " users, but " + std::to_string(count) + " inodes name it",
                block_offset(block) + 4);
            if (repairing()) {
                edit_block(block, BlockKind::xattr, 0, [n = count](std::span<u8> b) { put_le32(&b[4], n); });
                fix("xattr-refcount",
                    "Set the users of the extended attribute block " + std::to_string(block) + " to " +
                        std::to_string(count),
                    block_offset(block) + 4);
            }
        }
    }
    report_.stats.records_in_use = static_cast<u64>(count_set_bits(inode_bitmap_, inodes_));
    return {};
}

/// Checks the checksum, the mode and the sizes, then walks the blocks of an inode that the bitmap marks.
void ExtChecker::check_inode(u32 number, std::span<const u8> raw) {
    InodeFacts& f = facts_[number];
    f.mode = le16(&raw[ino::mode]);
    f.links = le16(&raw[ino::links_count]);
    f.dtime = le32(&raw[ino::dtime]);
    f.in_bitmap = inode_marked(number);
    const u64 offset =
        block_offset(desc_block((number - 1) / ipg_, gd::inode_table_lo)) + u64{(number - 1) % ipg_} * isz_;
    if (!f.in_bitmap) {
        return;
    }
    if (csum_->metadata()) {
        std::vector<u8> copy(raw.begin(), raw.end());
        csum_->set_inode(copy, number);
        if (!std::equal(copy.begin(), copy.end(), raw.begin())) {
            add(FindingLevel::problem, "inode-checksum",
                "Inode " + std::to_string(number) + " has a checksum that does not agree with it", offset);
            if (repairing()) {
                edit_inode(number, [](std::span<u8>) {});
                fix("inode-checksum", "Set the checksum of inode " + std::to_string(number), offset);
            }
        }
    }
    const u16 type = type_of(f.mode);
    const u32 flags = le32(&raw[ino::flags]);
    const u64 xattr = le32(&raw[ino::file_acl_lo]) | (static_cast<u64>(le16(&raw[ino::file_acl_hi])) << 32U);
    if (number == kResizeInode) {
        check_resize_inode(raw, offset);
        return;
    }
    if ((number == kUserQuotaInode || number == kGroupQuotaInode) &&
        ((ro_ & feature::ro_quota) == 0 ||
         le32(&super_[number == kUserQuotaInode ? sb::usr_quota_inum : sb::grp_quota_inum]) != number) &&
        (le16(&raw[ino::links_count]) != 0 || le32(&raw[ino::blocks_lo]) != 0 || le32(&raw[ino::block]) != 0)) {
        // e2fsck: a quota inode that the volume does not use must be empty.
        add(FindingLevel::warning, "quota-inode",
            "Inode " + std::to_string(number) + " is a quota inode that the volume does not use, but it has data",
            offset);
        if (repairing()) {
            edit_inode(number, [](std::span<u8> b) { std::fill(b.begin(), b.end(), u8{0}); });
            fix("quota-inode", "Cleared inode " + std::to_string(number) + ", a quota inode that is not used", offset);
            return;  // Its blocks are not in the ledger: pass 5 frees them.
        }
    }
    if (number < first_ino_ && number != kRootInode && number != kJournalInode && number != kBadBlocksInode &&
        f.mode == 0) {
        // A reserved inode that the volume does not use has no blocks.
        if (const u64 counted = le32(&raw[ino::blocks_lo]); counted != 0 && number != kResizeInode) {
            add(FindingLevel::warning, "inode-blocks",
                "Inode " + std::to_string(number) + " is not used, but gives " + std::to_string(counted) +
                    " in i_blocks",
                offset + ino::blocks_lo);
            if (repairing()) {
                edit_inode(number, [](std::span<u8> b) {
                    put_le32(&b[ino::blocks_lo], 0);
                    put_le16(&b[ino::blocks_hi], 0);
                });
                fix("inode-blocks", "Set i_blocks of inode " + std::to_string(number) + " to 0",
                    offset + ino::blocks_lo);
            }
        }
        return;
    }
    if (number >= first_ino_ || number == kRootInode) {
        if (f.links == 0 && !orphans_.contains(number)) {
            add(FindingLevel::problem, "inode-unlinked",
                "Inode " + std::to_string(number) + " is marked in use, but its link count is 0", offset);
        }
        if (!type_valid(type)) {
            add(FindingLevel::problem, "inode-mode",
                "Inode " + std::to_string(number) + " has the mode " + hex(f.mode, 4) + "h, which has no file type",
                offset);
            if (repairing()) {
                clear_inode(number, "inode-mode", "it has no file type");
            }
            return;
        }
    }
    if (number == kRootInode && type != kTypeDir) {
        add(FindingLevel::problem, "root-invalid", "Inode 2 (the root folder) is not a folder", offset);
    }
    if (isz_ > 128 && 128U + le16(&raw[ino::extra_isize]) > isz_) {
        add(FindingLevel::problem, "inode-extra-size",
            "Inode " + std::to_string(number) + " gives an extra size past the end of the inode", offset);
        if (repairing()) {
            const auto extra = static_cast<u16>(std::min<u32>(32, isz_ - 128));
            edit_inode(number, [extra](std::span<u8> b) { put_le16(&b[ino::extra_isize], extra); });
            fix("inode-extra-size",
                "Set the extra size of inode " + std::to_string(number) + " to " + std::to_string(extra),
                offset + ino::extra_isize);
        }
    }
    if (le32(&raw[ino::faddr]) != 0) {
        add(FindingLevel::warning, "inode-faddr",
            "Inode " + std::to_string(number) + " has a fragment address, which Linux does not use",
            offset + ino::faddr);
        if (repairing()) {
            edit_inode(number, [](std::span<u8> b) { put_le32(&b[ino::faddr], 0); });
            fix("inode-faddr", "Cleared the fragment address of inode " + std::to_string(number), offset + ino::faddr);
        }
    }
    // The reserved inodes (the journal, the resize inode and so on) are not files of the user.
    if (type == kTypeDir) {
        ++report_.stats.folders;
    } else if (type == kTypeFile && number >= first_ino_) {
        ++report_.stats.files;
    }

    u64 blocks = 0;
    last_written_ = 0;
    bool xattr_kept = xattr != 0;
    if (xattr != 0) {
        if (!block_valid(xattr)) {
            add(FindingLevel::problem, "block-invalid",
                "Inode " + std::to_string(number) + " names the extended attribute block " + std::to_string(xattr) +
                    ", which is not in the volume",
                offset + ino::file_acl_lo);
            xattr_kept = false;
        } else if (const bool good =
                       ++xattr_refs_[xattr] == 1 ? check_xattr_block(number, xattr) : !bad_xattr_.contains(xattr);
                   good || !repairing()) {
            blocks += 1;
        } else {
            xattr_kept = false;
            --xattr_refs_[xattr];
        }
        if (!xattr_kept && repairing()) {
            edit_inode(number, [](std::span<u8> b) {
                put_le32(&b[ino::file_acl_lo], 0);
                put_le16(&b[ino::file_acl_hi], 0);
            });
            fix(block_valid(xattr) ? "xattr-block" : "block-invalid",
                "Removed the extended attribute block " + std::to_string(xattr) + " from inode " +
                    std::to_string(number),
                offset + ino::file_acl_lo);
        }
    }
    const u64 size = le32(&raw[ino::size_lo]) | (static_cast<u64>(le32(&raw[ino::size_high])) << 32U);
    const u64 counted = le32(&raw[ino::blocks_lo]) | (static_cast<u64>(le16(&raw[ino::blocks_hi])) << 32U);
    const u64 data_blocks = (counted * 512 / bs_) - (xattr != 0 && counted * 512 >= bs_ ? 1 : 0);
    const bool inline_data = (flags & ino::flag_inline_data) != 0;
    const bool fast_link = type == kTypeLink && size < 60 && data_blocks == 0;
    const bool has_blocks = !inline_data && !fast_link &&
                            (type == kTypeFile || type == kTypeDir || type == kTypeLink || number == kJournalInode ||
                             number == kBadBlocksInode || (number < first_ino_ && f.mode != 0));
    std::vector<DirRun> runs;
    std::vector<DirRun>* dir_runs = type == kTypeDir || number == kJournalInode ? &runs : nullptr;
    if (has_blocks) {
        if ((flags & ino::flag_extents) != 0) {
            u64 next = 0;
            const Slot root{Holder::inode, number, 0, static_cast<u32>(ino::block)};
            if (!walk_extents(number, csum_->inode_seed(number, le32(&raw[ino::generation])),
                              raw.subspan(ino::block, 60), root, 0, true, blocks, dir_runs, next) &&
                repairing() && number >= first_ino_) {
                clear_inode(number, "extent-header", "the root of its extent tree is not valid");
                return;
            }
        } else {
            u64 logical = 0;
            for (usize i = 0; i < 12; ++i, ++logical) {
                if (const u32 p = le32(&raw[ino::block + 4 * i]); p != 0) {
                    if (number == kBadBlocksInode) {
                        reserved_.push_back({p, 1, 0});
                        continue;
                    }
                    const Slot slot{Holder::inode, number, 0, static_cast<u32>(ino::block + 4 * i)};
                    if (add_data(number, p, 1, logical, dir_runs)) {
                        blocks += 1;
                        last_written_ = std::max(last_written_, logical + 1);
                        if (repairing()) {
                            block_refs_.push_back({p, 1, number, Shape::pointer, slot});
                        }
                    } else if (repairing()) {
                        edit_slot(slot, [](std::span<u8> b) { put_le32(b.data(), 0); });
                        fix("block-invalid",
                            "Removed block " + std::to_string(p) + " from inode " + std::to_string(number),
                            offset + slot.at);
                    }
                }
            }
            u64 span = 1;
            for (u32 level = 1; level <= 3; ++level) {
                span *= bs_ / 4;
                if (const u32 p = le32(&raw[ino::block + 4 * (11 + usize{level})]); p != 0) {
                    u64 at = logical;
                    const Slot slot{Holder::inode, number, 0, static_cast<u32>(ino::block + 4 * (11 + usize{level}))};
                    walk_pointers(number, p, slot, level, at, blocks, dir_runs);
                }
                logical += span;
            }
        }
    }
    if (number == kJournalInode && journal_block_ == 0 && (compat_ & feature::compat_has_journal) != 0) {
        if (!runs.empty()) {
            journal_block_ = runs.front().start;
        }
    }
    // i_blocks counts 512-byte units, or blocks with HUGE_FILE on the inode.
    const u64 expected = (flags & ino::flag_huge_file) != 0 ? blocks : blocks * (bs_ / 512);
    if (has_blocks && number != kBadBlocksInode && counted != expected) {
        add(FindingLevel::warning, "inode-blocks",
            "Inode " + std::to_string(number) + " gives " + std::to_string(counted) + " in i_blocks, but uses " +
                std::to_string(expected),
            offset + ino::blocks_lo);
        if (repairing()) {
            edit_inode(number, [expected](std::span<u8> b) {
                put_le32(&b[ino::blocks_lo], static_cast<u32>(expected));
                put_le16(&b[ino::blocks_hi], static_cast<u16>(expected >> 32U));
            });
            fix("inode-blocks", "Set i_blocks of inode " + std::to_string(number) + " to " + std::to_string(expected),
                offset + ino::blocks_lo);
        }
    }
    // e2fsck: the size of a file reaches at least into its last written block.
    const u64 per_block = bs_ / 4;
    const u64 max_size = (flags & ino::flag_extents) != 0
                             ? ((u64{1} << 32U) - 1) * bs_
                             : (12 + per_block + per_block * per_block + per_block * per_block * per_block) * bs_;
    if (type == kTypeFile && has_blocks &&
        ((last_written_ != 0 && size < (last_written_ - 1) * bs_) || size > max_size)) {
        add(FindingLevel::problem, "file-size",
            "Inode " + std::to_string(number) + " has the size " + std::to_string(size) + ", but data up to block " +
                std::to_string(last_written_),
            offset + ino::size_lo);
        if (repairing()) {
            const u64 bytes = last_written_ * bs_;
            edit_inode(number, [bytes](std::span<u8> b) {
                put_le32(&b[ino::size_lo], static_cast<u32>(bytes));
                put_le32(&b[ino::size_high], static_cast<u32>(bytes >> 32U));
            });
            fix("file-size",
                "Set the size of inode " + std::to_string(number) + " to " + std::to_string(bytes) +
                    " bytes, the end of its last block",
                offset + ino::size_lo);
        }
    }
    if (type == kTypeDir) {
        u64 mapped = 0;
        for (const auto& r : runs) {
            mapped = std::max(mapped, r.logical + r.count);
        }
        if (!inline_data && (size == 0 || size % bs_ != 0 || mapped * bs_ != size)) {
            add(FindingLevel::problem, "dir-size",
                "The folder of inode " + std::to_string(number) + " has the size " + std::to_string(size) +
                    " and blocks for " + std::to_string(mapped * bs_) + " bytes",
                offset + ino::size_lo);
            if (repairing() && mapped != 0) {
                const u64 bytes = mapped * bs_;
                edit_inode(number, [bytes](std::span<u8> b) {
                    put_le32(&b[ino::size_lo], static_cast<u32>(bytes));
                    put_le32(&b[ino::size_high], static_cast<u32>(bytes >> 32U));
                });
                fix("dir-size",
                    "Set the size of the folder of inode " + std::to_string(number) + " to " + std::to_string(bytes) +
                        " bytes, the size of its blocks",
                    offset + ino::size_lo);
            }
        }
        if (!inline_data) {
            const bool indexed = (flags & ino::flag_index) != 0 && (compat_ & feature::compat_dir_index) != 0;
            dir_index_[number] = dirs_.size();
            dirs_.push_back(Directory{number, csum_->inode_seed(number, le32(&raw[ino::generation])),
                                      (flags & ino::flag_encrypt) != 0, indexed, (flags & ino::flag_casefold) != 0,
                                      std::move(runs)});
        }
    }
}

/// The reserved GDT blocks follow the descriptors of group 0; each is an indirect block that lists its copies in the
/// groups with a superblock copy, and the double indirect block of inode 7 lists each of them at the place of the
/// descriptor block that it can become.
std::vector<ExtChecker::ResizeBlock> ExtChecker::resize_layout() const {
    const u32 rsv = le16(&super_[sb::reserved_gdt]);
    const u32 per_block = bs_ / 4;
    std::vector<ResizeBlock> out;
    out.reserve(rsv);
    for (u32 i = 0; i < rsv; ++i) {
        ResizeBlock r;
        r.slot = (gdt_blocks_ + i) % per_block;
        r.primary = u64{first_data_} + 1 + gdt_blocks_ + i;
        for (u32 g = 1; g < groups_ && r.backups.size() < per_block; ++g) {
            if (ext::group_has_super(g, super_)) {
                r.backups.push_back(r.primary + u64{g} * bpg_);
            }
        }
        out.push_back(std::move(r));
    }
    return out;
}

/// Compares inode 7 with the layout, as e2fsck does: a regular file with links, only the double indirect block, and
/// each reserved GDT block at its place with its copies. i_blocks counts all these blocks.
void ExtChecker::check_resize_inode(std::span<const u8> raw, u64 offset) {
    const u32 dind = le32(&raw[ino::block + 4 * 13]);
    if ((compat_ & feature::compat_resize_inode) == 0) {
        if (dind != 0 && block_valid(dind)) {
            ledger_.add(dind, 1, kResizeInode);
        }
        return;
    }
    bool ok = le16(&raw[ino::links_count]) != 0 && type_of(le16(&raw[ino::mode])) == kTypeFile && block_valid(dind);
    for (usize i = 0; i < 15 && ok; ++i) {
        ok = i == 13 || le32(&raw[ino::block + 4 * i]) == 0;
    }
    u64 count = 1;
    std::vector<u8> dind_bytes(bs_);
    std::vector<u8> ind(bs_);
    if (ok && read(block_offset(dind), dind_bytes).ok()) {
        // Each entry that the layout does not name must be 0, in the double indirect block and in each list.
        std::vector<bool> named(bs_ / 4, false);
        for (const auto& r : resize_layout()) {
            named[r.slot] = true;
            if (le32(&dind_bytes[4 * usize{r.slot}]) != r.primary || !read(block_offset(r.primary), ind).ok()) {
                ok = false;
                break;
            }
            for (usize k = 0; k < bs_ / 4 && ok; ++k) {
                ok = le32(&ind[4 * k]) == (k < r.backups.size() ? r.backups[k] : 0U);
            }
            count += 1 + r.backups.size();
        }
        for (usize k = 0; k < named.size() && ok; ++k) {
            ok = named[k] || le32(&dind_bytes[4 * k]) == 0;
        }
    } else {
        ok = false;
    }
    if (!ok) {
        add(FindingLevel::problem, "resize-inode",
            "The resize inode (inode 7) does not list the reserved GDT blocks of the volume", offset);
        rebuild_resize_ = repairing();
        return;
    }
    ledger_.add(dind, 1, kResizeInode);
    const u64 counted = le32(&raw[ino::blocks_lo]) | (static_cast<u64>(le16(&raw[ino::blocks_hi])) << 32U);
    const u64 expected = count * (bs_ / 512);
    if (counted != expected) {
        add(FindingLevel::warning, "inode-blocks",
            "Inode 7 gives " + std::to_string(counted) + " in i_blocks, but uses " + std::to_string(expected),
            offset + ino::blocks_lo);
        if (repairing()) {
            edit_inode(kResizeInode, [expected](std::span<u8> b) {
                put_le32(&b[ino::blocks_lo], static_cast<u32>(expected));
                put_le16(&b[ino::blocks_hi], static_cast<u16>(expected >> 32U));
            });
            fix("inode-blocks", "Set i_blocks of inode 7 to " + std::to_string(expected), offset + ino::blocks_lo);
        }
    }
}

/// Checks the header and the order of each node; the blocks of the tree count as blocks of the inode. In the repair
/// mode it removes the entries that are not valid from the node after the walk of the node.
bool ExtChecker::walk_extents(u32 number, u32 seed, std::span<const u8> node, const Slot& place, u32 depth, bool root,
                              u64& blocks, std::vector<DirRun>* runs, u64& next_logical) {
    const u16 entries = le16(&node[2]);
    const u16 max = le16(&node[4]);
    const u16 node_depth = le16(&node[6]);
    if (le16(&node[0]) != ext::kExtentMagic || max > (node.size() - 12) / 12 || entries > max ||
        node_depth > kMaxExtentDepth || (!root && u32{node_depth} + 1U != depth)) {
        add(FindingLevel::problem, "extent-header",
            "An extent tree node of inode " + std::to_string(number) + " has a header that is not valid", 0);
        return false;
    }
    std::vector<usize> drop;
    const auto remove = [&](usize i, std::string_view code, const std::string& why) {
        if (repairing()) {
            drop.push_back(i);
            fix(code, "Removed an extent of inode " + std::to_string(number) + ": " + why, 0);
        }
    };
    for (usize i = 0; i < entries; ++i) {
        const u8* e = &node[12 + 12 * i];
        const u32 logical = le32(e);
        const Slot slot{place.holder, place.id, place.seed, static_cast<u32>(place.at + 12 + 12 * i)};
        if (logical < next_logical) {
            add(FindingLevel::problem, "extent-order",
                "The extents of inode " + std::to_string(number) + " are not in the order of their logical blocks", 0);
            if (!repairing()) {
                return true;
            }
            remove(i, "extent-order", "it is not in the order of the logical blocks");
            continue;
        }
        if (node_depth == 0) {
            const u16 len = le16(e + 4);
            const u64 count = len > 32768 ? len - 32768U : len;
            const u64 start = (static_cast<u64>(le16(e + 6)) << 32U) | le32(e + 8);
            if (count == 0) {
                add(FindingLevel::problem, "extent-header",
                    "An extent of inode " + std::to_string(number) + " has no blocks", 0);
                remove(i, "extent-header", "it has no blocks");
                continue;
            }
            if (add_data(number, start, count, logical, runs)) {
                blocks += count;
                if (len <= 32768) {
                    last_written_ = std::max(last_written_, u64{logical} + count);
                }
                if (repairing()) {
                    block_refs_.push_back({start, count, number, Shape::leaf, slot});
                }
            } else {
                next_logical = u64{logical} + count;
                remove(i, "block-invalid", "its blocks are not in the volume");
                continue;
            }
            next_logical = u64{logical} + count;
            continue;
        }
        const u64 child = le32(e + 4) | (static_cast<u64>(le16(e + 8)) << 32U);
        if (!block_valid(child)) {
            add(FindingLevel::problem, "block-invalid",
                "An extent index of inode " + std::to_string(number) + " names block " + std::to_string(child) +
                    ", which is not in the volume",
                0);
            remove(i, "block-invalid", "its index block is not in the volume");
            continue;
        }
        std::vector<u8> block(bs_);
        if (!read(block_offset(child), block).ok()) {
            add(FindingLevel::problem, "extent-read",
                "An extent tree block of inode " + std::to_string(number) + " cannot be read", block_offset(child));
            ledger_.add(child, 1, number);
            blocks += 1;
            continue;
        }
        if (csum_->metadata()) {
            auto copy = block;
            csum_->set_extent_block(copy, seed);
            if (copy != block) {
                add(FindingLevel::problem, "extent-checksum",
                    "An extent tree block of inode " + std::to_string(number) + " has a checksum that does not agree",
                    block_offset(child));
                if (repairing()) {
                    edit_block(child, BlockKind::extent, seed, [](std::span<u8>) {});
                    fix("extent-checksum",
                        "Set the checksum of an extent tree block of inode " + std::to_string(number),
                        block_offset(child));
                }
            }
        }
        const Slot inner{Holder::extent_block, child, seed, 0};
        if (!walk_extents(number, seed, block, inner, node_depth, false, blocks, runs, next_logical)) {
            if (repairing()) {
                remove(i, "extent-header", "its index block is not a valid node");
                continue;
            }
        }
        ledger_.add(child, 1, number);
        blocks += 1;
        if (repairing()) {
            block_refs_.push_back({child, 1, number, Shape::index, slot});
        }
    }
    if (!drop.empty()) {
        drop_extents(place, drop);
    }
    return true;
}

/// Reads the pointers of the block; each pointer of level 1 is a data block. In the repair mode a pointer that is not
/// valid becomes 0.
void ExtChecker::walk_pointers(u32 number, u64 block, const Slot& slot, u32 level, u64& logical, u64& blocks,
                               std::vector<DirRun>* runs) {
    const auto clear = [&](const Slot& at, u64 value) {
        if (repairing()) {
            edit_slot(at, [](std::span<u8> b) { put_le32(b.data(), 0); });
            fix("block-invalid", "Removed block " + std::to_string(value) + " from inode " + std::to_string(number), 0);
        }
    };
    if (!block_valid(block)) {
        add(FindingLevel::problem, "block-invalid",
            "An indirect block of inode " + std::to_string(number) + " is block " + std::to_string(block) +
                ", which is not in the volume",
            0);
        clear(slot, block);
        return;
    }
    ledger_.add(block, 1, number);
    blocks += 1;
    if (repairing()) {
        block_refs_.push_back({block, 1, number, Shape::pointer, slot});
    }
    std::vector<u8> bytes(bs_);
    if (!read(block_offset(block), bytes).ok()) {
        add(FindingLevel::problem, "block-read",
            "An indirect block of inode " + std::to_string(number) + " cannot be read", block_offset(block));
        return;
    }
    u64 span = 1;
    for (u32 l = 1; l < level; ++l) {
        span *= bs_ / 4;
    }
    for (usize i = 0; i < bs_ / 4; ++i, logical += span) {
        const u32 p = le32(&bytes[4 * i]);
        if (p == 0) {
            continue;
        }
        const Slot inner{Holder::indirect_block, block, 0, static_cast<u32>(4 * i)};
        if (level == 1) {
            if (number == kBadBlocksInode) {
                reserved_.push_back({p, 1, 0});
            } else if (add_data(number, p, 1, logical, runs)) {
                blocks += 1;
                last_written_ = std::max(last_written_, logical + 1);
                if (repairing()) {
                    block_refs_.push_back({p, 1, number, Shape::pointer, inner});
                }
            } else {
                clear(inner, p);
            }
        } else {
            u64 at = logical;
            walk_pointers(number, p, inner, level - 1, at, blocks, runs);
        }
    }
}

/// Adds the run to the ledger and to the runs of a directory, joined with the run before it when they follow.
bool ExtChecker::add_data(u32 number, u64 start, u64 count, u64 logical, std::vector<DirRun>* runs) {
    if (!block_valid(start) || start + count > blocks_) {
        add(FindingLevel::problem, "block-invalid",
            "Inode " + std::to_string(number) + " uses " + std::to_string(count) + " blocks from block " +
                std::to_string(start) + ", which are not in the volume",
            0);
        return false;
    }
    ledger_.add(start, count, number);
    if (runs != nullptr) {
        if (!runs->empty() && runs->back().start + runs->back().count == start &&
            runs->back().logical + runs->back().count == logical) {
            runs->back().count += count;
        } else {
            runs->push_back({logical, start, count});
        }
    }
    return true;
}

/// Checks the magic and the checksum of the block, and adds it to the ledger once with its own owner. In the repair
/// mode a block that is not an attribute block stays out of the ledger: the inodes lose it, and pass 5 frees it.
bool ExtChecker::check_xattr_block(u32 number, u64 block) {
    std::vector<u8> bytes(bs_);
    const bool readable = read(block_offset(block), bytes).ok();
    if (!readable || le32(bytes.data()) != ext::kXattrMagic) {
        add(FindingLevel::problem, "xattr-block",
            "The extended attribute block " + std::to_string(block) + " of inode " + std::to_string(number) +
                (readable ? " does not start with EA020000h" : " cannot be read"),
            block_offset(block));
        bad_xattr_.insert(block);
        if (!repairing()) {
            ledger_.add(block, 1, kXattrOwner + block);
        }
        return false;
    }
    ledger_.add(block, 1, kXattrOwner + block);
    if (csum_->metadata()) {
        auto copy = bytes;
        csum_->set_xattr_block(copy, block);
        if (copy != bytes) {
            add(FindingLevel::problem, "xattr-checksum",
                "The extended attribute block " + std::to_string(block) + " has a checksum that does not agree",
                block_offset(block) + 16);
            if (repairing()) {
                edit_block(block, BlockKind::xattr, 0, [](std::span<u8>) {});
                fix("xattr-checksum", "Set the checksum of the extended attribute block " + std::to_string(block),
                    block_offset(block) + 16);
            }
        }
    }
    return true;
}

/// Reads the first block of the journal: the magic, the block type and s_start (0 when the journal is empty).
void ExtChecker::check_journal() {
    if ((compat_ & feature::compat_has_journal) == 0 || le32(&super_[sb::journal_inum]) != kJournalInode) {
        return;
    }
    if (journal_block_ == 0) {
        add(FindingLevel::problem, "journal-invalid", "The volume has a journal, but inode 8 has no blocks", 0);
        return;
    }
    std::array<u8, 64> head{};
    if (!read(block_offset(journal_block_), head).ok()) {
        add(FindingLevel::problem, "journal-invalid", "The journal superblock cannot be read",
            block_offset(journal_block_));
        return;
    }
    const u32 type = be32(head.data() + 4);
    if (be32(head.data()) != kJournalMagic || (type != 3 && type != 4)) {
        add(FindingLevel::problem, "journal-invalid", "The journal superblock does not have the magic number of jbd2",
            block_offset(journal_block_));
        return;
    }
    if (be32(head.data() + 0x1C) != 0 && (incompat_ & feature::incompat_recover) == 0) {
        add(FindingLevel::warning, "journal-needs-recovery",
            "The journal has transactions, but the superblock does not ask for a recovery",
            block_offset(journal_block_) + 0x1C);
    }
}

/// Runs check_allocation() with the block bitmap, then compares the counts.
void ExtChecker::check_counts() {
    check_allocation(
        ledger_, block_bitmap_, blocks_, reserved_, [this](u64 owner) { return describe(owner); },
        [this](u64 block) { return block_offset(block); });
    if (rebuild_resize_) {
        rebuild_resize_inode();
    }
    report_.stats.clusters = blocks_;

    // Pass 5 of e2fsck: the inode bitmap against the inodes that the directories name, and the counts. A bit past the
    // initialized part of the inode table marks an inode that pass 1 did not read.
    for (u32 g = 0; g < groups_ && csum_->groups(); ++g) {
        if (!group_ok_[g] || (group_flags(g) & gd::inode_uninit) != 0) {
            continue;
        }
        const u64 first = u64{g} * ipg_;
        const u64 end = std::min<u64>(first + ipg_, inodes_);
        for_each_bit_run(inode_bitmap_, first + initialized_inodes(g), end, true, [&](u64 from, u64 count) {
            add(FindingLevel::warning, "inode-bitmap-lost",
                "The inode bitmap marks " + std::to_string(count) + " inodes from inode " + std::to_string(from + 1) +
                    " in the part of the inode table of group " + std::to_string(g) + " that is not initialized",
                block_offset(desc_block(g, gd::inode_bitmap_lo)));
            if (repairing() && !rescan_) {
                for (u64 i = from; i < from + count; ++i) {
                    mark_inode(static_cast<u32>(i + 1), false);
                }
                fix("inode-bitmap-lost",
                    "Cleared " + std::to_string(count) + " bits of the inode bitmap from inode " +
                        std::to_string(from + 1),
                    block_offset(desc_block(g, gd::inode_bitmap_lo)));
            }
        });
    }
    u64 free_blocks = 0;
    u64 free_inodes = 0;
    for (u32 g = 0; g < groups_; ++g) {
        const u64 first = group_first(g);
        const u64 len = group_len(g);
        u64 used = 0;
        for_each_bit_run(block_bitmap_, first, first + len, true, [&](u64, u64 count) { used += count; });
        const u64 free_b = len - used;
        free_blocks += free_b;
        u32 free_i = 0;
        u32 dirs = 0;
        for (u32 i = 0; i < ipg_ && u64{g} * ipg_ + i < inodes_; ++i) {
            const u32 n = g * ipg_ + i + 1;
            if (!facts_[n].in_bitmap) {
                ++free_i;
            } else if (type_of(facts_[n].mode) == kTypeDir) {
                ++dirs;
            }
        }
        free_inodes += free_i;
        if (!group_ok_[g]) {
            continue;
        }
        const u64 desc_at = block_offset(u64{first_data_} + 1) + u64{g} * desc_size_;
        const u32 desc_free_b = desc_count(g, gd::free_blocks_lo, gd::free_blocks_hi);
        const u32 desc_free_i = desc_count(g, gd::free_inodes_lo, gd::free_inodes_hi);
        const auto set_count = [&](usize lo, usize hi, u64 value) {
            put_le16(&gdt_[usize{g} * desc_size_ + lo], static_cast<u16>(value));
            if (desc_size_ >= 64) {
                put_le16(&gdt_[usize{g} * desc_size_ + hi], static_cast<u16>(value >> 16U));
            }
            group_dirty_[g] = true;
        };
        if (desc_free_b != free_b || desc_free_i != free_i) {
            add(FindingLevel::warning, "group-free-count",
                "Group " + std::to_string(g) + " gives " + std::to_string(desc_free_b) + " free blocks and " +
                    std::to_string(desc_free_i) + " free inodes; its bitmaps give " + std::to_string(free_b) + " and " +
                    std::to_string(free_i),
                desc_at + gd::free_blocks_lo);
            if (repairing()) {
                set_count(gd::free_blocks_lo, gd::free_blocks_hi, free_b);
                set_count(gd::free_inodes_lo, gd::free_inodes_hi, free_i);
                fix("group-free-count", "Set the free counts of group " + std::to_string(g) + " to the bitmaps",
                    desc_at + gd::free_blocks_lo);
            }
        }
        if (desc_count(g, gd::used_dirs_lo, gd::used_dirs_hi) != dirs) {
            add(FindingLevel::warning, "group-dir-count",
                "Group " + std::to_string(g) + " gives " +
                    std::to_string(desc_count(g, gd::used_dirs_lo, gd::used_dirs_hi)) + " folders, but has " +
                    std::to_string(dirs),
                desc_at + gd::used_dirs_lo);
            if (repairing()) {
                set_count(gd::used_dirs_lo, gd::used_dirs_hi, dirs);
                fix("group-dir-count",
                    "Set the folder count of group " + std::to_string(g) + " to " + std::to_string(dirs),
                    desc_at + gd::used_dirs_lo);
            }
        }
    }
    u64 super_free = le32(&super_[sb::free_blocks_lo]);
    if ((incompat_ & feature::incompat_64bit) != 0) {
        super_free |= static_cast<u64>(le32(&super_[sb::free_blocks_hi])) << 32U;
    }
    if (super_free != free_blocks || le32(&super_[sb::free_inodes]) != free_inodes) {
        add(FindingLevel::info, "super-free-count",
            "The superblock gives " + std::to_string(super_free) + " free blocks and " +
                std::to_string(le32(&super_[sb::free_inodes])) + " free inodes; the bitmaps give " +
                std::to_string(free_blocks) + " and " + std::to_string(free_inodes) +
                ". The system updates these counts at the unmount",
            1024 + sb::free_blocks_lo);
        // The counts are only a note for the check; a repair that writes other changes sets them too, as e2fsck.
        if (repairing() && has_actions()) {
            put_le32(&super_[sb::free_blocks_lo], static_cast<u32>(free_blocks));
            if ((incompat_ & feature::incompat_64bit) != 0) {
                put_le32(&super_[sb::free_blocks_hi], static_cast<u32>(free_blocks >> 32U));
            }
            put_le32(&super_[sb::free_inodes], static_cast<u32>(free_inodes));
            super_dirty_ = true;
            fix("super-free-count", "Set the free counts of the superblock to the bitmaps", 1024 + sb::free_blocks_lo);
        }
    }
}

}  // namespace detail

/// Runs the ext checker.
Result<ConsistencyReport> check_ext(BlockSource& volume, const CheckOptions& options) {
    detail::ExtChecker checker(volume, options);
    return checker.run();
}

/// Reads the magic number of the superblock.
bool has_ext(BlockSource& volume) {
    std::array<u8, 2> magic{};
    return volume.block_count() * volume.block_size() >= 2048 && volume.read_bytes(1024 + 0x38, magic).ok() &&
           magic[0] == 0x53 && magic[1] == 0xEF;
}

}  // namespace dc::fs
