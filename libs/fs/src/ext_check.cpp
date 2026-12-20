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

    if (csum_->metadata()) {
        auto copy = super_;
        csum_->set_super(copy);
        if (copy != super_) {
            add(FindingLevel::problem, "super-checksum", "The checksum of the superblock does not agree with it",
                1024 + sb::checksum);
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
    const u32 rsv = (compat_ & feature::compat_resize_inode) != 0 ? le16(&super_[sb::reserved_gdt]) : 0U;
    gdt_.resize(usize{gdt_blocks} * bs_);
    if (auto r = read(block_offset(u64{first_data_} + 1), gdt_); !r.ok()) {
        return r;
    }
    gdt_.resize(usize{groups_} * desc_size_);
    group_ok_.assign(groups_, true);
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
                }
            }
            for_each_bit_run(block, 0, len, true, [&](u64 from, u64 count) { set_bits(first + from, count); });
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
            }
        }
        for (u32 i = 0; i < ipg_ && u64{g} * ipg_ + i < inodes_; ++i) {
            if (((block[i / 8] >> (i % 8)) & 1U) != 0) {
                const u32 n = g * ipg_ + i;
                inode_bitmap_[n / 8] |= static_cast<u8>(1U << (n % 8));
            }
        }
    }
    return {};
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
        }
    }
    const u16 type = type_of(f.mode);
    const u32 flags = le32(&raw[ino::flags]);
    const u64 xattr = le32(&raw[ino::file_acl_lo]) | (static_cast<u64>(le16(&raw[ino::file_acl_hi])) << 32U);
    if (number == kResizeInode) {
        // The double indirect block lists the reserved GDT blocks, which are reserved already.
        if (const u32 dind = le32(&raw[ino::block + 4 * 13]); dind != 0 && block_valid(dind)) {
            ledger_.add(dind, 1, number);
        }
        return;
    }
    if (number < first_ino_ && number != kRootInode && number != kJournalInode && number != kBadBlocksInode &&
        f.mode == 0) {
        return;  // A reserved inode that the volume does not use.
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
            return;
        }
    }
    if (number == kRootInode && type != kTypeDir) {
        add(FindingLevel::problem, "root-invalid", "Inode 2 (the root folder) is not a folder", offset);
    }
    if (isz_ > 128 && 128U + le16(&raw[ino::extra_isize]) > isz_) {
        add(FindingLevel::problem, "inode-extra-size",
            "Inode " + std::to_string(number) + " gives an extra size past the end of the inode", offset);
    }
    // The reserved inodes (the journal, the resize inode and so on) are not files of the user.
    if (type == kTypeDir) {
        ++report_.stats.folders;
    } else if (type == kTypeFile && number >= first_ino_) {
        ++report_.stats.files;
    }

    u64 blocks = 0;
    if (xattr != 0) {
        if (!block_valid(xattr)) {
            add(FindingLevel::problem, "block-invalid",
                "Inode " + std::to_string(number) + " names the extended attribute block " + std::to_string(xattr) +
                    ", which is not in the volume",
                offset + ino::file_acl_lo);
        } else {
            blocks += 1;
            if (++xattr_refs_[xattr] == 1) {
                check_xattr_block(number, xattr);
            }
        }
    }
    const u64 size = le32(&raw[ino::size_lo]) | (static_cast<u64>(le32(&raw[ino::size_high])) << 32U);
    const u64 counted = le32(&raw[ino::blocks_lo]) | (static_cast<u64>(le16(&raw[ino::blocks_hi])) << 32U);
    const u64 data_blocks = (counted * 512 / bs_) - (xattr != 0 ? 1 : 0);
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
            walk_extents(number, csum_->inode_seed(number, le32(&raw[ino::generation])), raw.subspan(ino::block, 60), 0,
                         true, blocks, dir_runs, next);
        } else {
            u64 logical = 0;
            for (usize i = 0; i < 12; ++i, ++logical) {
                if (const u32 p = le32(&raw[ino::block + 4 * i]); p != 0) {
                    if (number == kBadBlocksInode) {
                        reserved_.push_back({p, 1, 0});
                        continue;
                    }
                    if (add_data(number, p, 1, logical, dir_runs)) {
                        blocks += 1;
                    }
                }
            }
            u64 span = 1;
            for (u32 level = 1; level <= 3; ++level) {
                span *= bs_ / 4;
                if (const u32 p = le32(&raw[ino::block + 4 * (11 + usize{level})]); p != 0) {
                    u64 at = logical;
                    walk_pointers(number, p, level, at, blocks, dir_runs);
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
        }
        if (!inline_data) {
            dirs_.push_back(Directory{number, csum_->inode_seed(number, le32(&raw[ino::generation])),
                                      (flags & ino::flag_encrypt) != 0, std::move(runs)});
        }
    }
}

/// Checks the header and the order of each node; the blocks of the tree count as blocks of the inode.
void ExtChecker::walk_extents(u32 number, u32 seed, std::span<const u8> node, u32 depth, bool root, u64& blocks,
                              std::vector<DirRun>* runs, u64& next_logical) {
    const u16 entries = le16(&node[2]);
    const u16 max = le16(&node[4]);
    const u16 node_depth = le16(&node[6]);
    if (le16(&node[0]) != ext::kExtentMagic || max > (node.size() - 12) / 12 || entries > max ||
        node_depth > kMaxExtentDepth || (!root && u32{node_depth} + 1U != depth)) {
        add(FindingLevel::problem, "extent-header",
            "An extent tree node of inode " + std::to_string(number) + " has a header that is not valid", 0);
        return;
    }
    for (usize i = 0; i < entries; ++i) {
        const u8* e = &node[12 + 12 * i];
        const u32 logical = le32(e);
        if (logical < next_logical) {
            add(FindingLevel::problem, "extent-order",
                "The extents of inode " + std::to_string(number) + " are not in the order of their logical blocks", 0);
            return;
        }
        if (node_depth == 0) {
            const u16 len = le16(e + 4);
            const u64 count = len > 32768 ? len - 32768U : len;
            const u64 start = (static_cast<u64>(le16(e + 6)) << 32U) | le32(e + 8);
            if (count == 0) {
                add(FindingLevel::problem, "extent-header",
                    "An extent of inode " + std::to_string(number) + " has no blocks", 0);
                continue;
            }
            if (add_data(number, start, count, logical, runs)) {
                blocks += count;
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
            continue;
        }
        ledger_.add(child, 1, number);
        blocks += 1;
        std::vector<u8> block(bs_);
        if (!read(block_offset(child), block).ok()) {
            add(FindingLevel::problem, "extent-read",
                "An extent tree block of inode " + std::to_string(number) + " cannot be read", block_offset(child));
            continue;
        }
        if (csum_->metadata()) {
            auto copy = block;
            csum_->set_extent_block(copy, seed);
            if (copy != block) {
                add(FindingLevel::problem, "extent-checksum",
                    "An extent tree block of inode " + std::to_string(number) + " has a checksum that does not agree",
                    block_offset(child));
            }
        }
        walk_extents(number, seed, block, node_depth, false, blocks, runs, next_logical);
    }
}

/// Reads the pointers of the block; each pointer of level 1 is a data block.
void ExtChecker::walk_pointers(u32 number, u64 block, u32 level, u64& logical, u64& blocks, std::vector<DirRun>* runs) {
    if (!block_valid(block)) {
        add(FindingLevel::problem, "block-invalid",
            "An indirect block of inode " + std::to_string(number) + " is block " + std::to_string(block) +
                ", which is not in the volume",
            0);
        return;
    }
    ledger_.add(block, 1, number);
    blocks += 1;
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
        if (level == 1) {
            if (number == kBadBlocksInode) {
                reserved_.push_back({p, 1, 0});
            } else if (add_data(number, p, 1, logical, runs)) {
                blocks += 1;
            }
        } else {
            u64 at = logical;
            walk_pointers(number, p, level - 1, at, blocks, runs);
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

/// Checks the magic and the checksum of the block, and adds it to the ledger once with its own owner.
void ExtChecker::check_xattr_block(u32 number, u64 block) {
    ledger_.add(block, 1, kXattrOwner + block);
    std::vector<u8> bytes(bs_);
    if (!read(block_offset(block), bytes).ok()) {
        add(FindingLevel::problem, "xattr-block",
            "The extended attribute block " + std::to_string(block) + " of inode " + std::to_string(number) +
                " cannot be read",
            block_offset(block));
        return;
    }
    if (le32(bytes.data()) != ext::kXattrMagic) {
        add(FindingLevel::problem, "xattr-block",
            "The extended attribute block " + std::to_string(block) + " of inode " + std::to_string(number) +
                " does not start with EA020000h",
            block_offset(block));
        return;
    }
    if (csum_->metadata()) {
        auto copy = bytes;
        csum_->set_xattr_block(copy, block);
        if (copy != bytes) {
            add(FindingLevel::problem, "xattr-checksum",
                "The extended attribute block " + std::to_string(block) + " has a checksum that does not agree",
                block_offset(block) + 16);
        }
    }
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
    report_.stats.clusters = blocks_;

    // Pass 5 of e2fsck: the inode bitmap against the inodes that the directories name, and the counts.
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
        if (desc_free_b != free_b || desc_free_i != free_i) {
            add(FindingLevel::warning, "group-free-count",
                "Group " + std::to_string(g) + " gives " + std::to_string(desc_free_b) + " free blocks and " +
                    std::to_string(desc_free_i) + " free inodes; its bitmaps give " + std::to_string(free_b) + " and " +
                    std::to_string(free_i),
                desc_at + gd::free_blocks_lo);
        }
        if (desc_count(g, gd::used_dirs_lo, gd::used_dirs_hi) != dirs) {
            add(FindingLevel::warning, "group-dir-count",
                "Group " + std::to_string(g) + " gives " +
                    std::to_string(desc_count(g, gd::used_dirs_lo, gd::used_dirs_hi)) + " folders, but has " +
                    std::to_string(dirs),
                desc_at + gd::used_dirs_lo);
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
