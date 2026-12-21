// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

/// @file
/// Passes 2, 3 and 4 of the ext checker: each entry of each directory block and the htree index of each hashed
/// folder, the folder tree from the root, and the link count of each inode against the entries that name it. The
/// repair of the folders is here too: it removes the entries that are not valid, gives new names to duplicates,
/// removes an htree index that is not valid, and connects the files and folders that no folder names to lost+found.

#include "ext_checker.hpp"
#include "le_bytes.hpp"

#include <algorithm>
#include <ctime>
#include <deque>

namespace dc::fs::detail {

namespace {

namespace feature = ext::feature;
namespace ino = ext::ino;

/// The root folder.
constexpr u32 kRootInode = 2;
/// The file types of the mode.
constexpr u16 kTypeDir = 0x4000;
/// The bytes of the head of a directory entry.
constexpr usize kEntryHead = 8;
/// The bytes of the checksum tail entry of a directory block.
constexpr usize kTailBytes = 12;
/// The file type of the checksum tail entry.
constexpr u8 kTailType = 0xDE;
/// The most links that a folder counts with DIR_NLINK; a folder with more has the link count 1.
constexpr u32 kMaxLinks = 65000;
/// The end of the hash space: the upper bound of the last leaf of an htree index.
constexpr u64 kHashEnd = u64{1} << 32U;

/// Gives the file type of a directory entry for a mode (0 for none).
u8 entry_type_of(u16 mode) noexcept {
    switch (mode & 0xF000U) {
        case 0x8000: return 1;
        case 0x4000: return 2;
        case 0x2000: return 3;
        case 0x6000: return 4;
        case 0x1000: return 5;
        case 0xC000: return 6;
        case 0xA000: return 7;
        default: return 0;
    }
}

/// Decodes rec_len: blocks of 64 KiB keep 65536 as 65535 or 0, and larger lengths in the low two bits.
usize rec_len_of(u16 raw, u32 block_bytes) noexcept {
    if (block_bytes < 65536) {
        return raw;
    }
    if (raw == 65535 || raw == 0) {
        return 65536;
    }
    return (raw & 65532U) | ((raw & 3U) << 16U);
}

/// Encodes a length as rec_len, the reverse of rec_len_of().
u16 rec_len_raw(usize length, u32 block_bytes) noexcept {
    if (block_bytes < 65536) {
        return static_cast<u16>(length);
    }
    if (length == 65536) {
        return 65535;
    }
    return static_cast<u16>((length & 65532U) | ((length >> 16U) & 3U));
}

/// Gives the bytes that an entry with a name of a length needs: the head and the name, rounded up to 4.
usize entry_bytes(usize name_len) noexcept {
    return (kEntryHead + name_len + 3) & ~usize{3};
}

/// Writes the checksum tail entry at the end of a directory block (the checksum comes later).
void write_tail(std::span<u8> block) noexcept {
    u8* t = &block[block.size() - kTailBytes];
    std::fill(t, t + kTailBytes, u8{0});
    put_le16(t + 4, static_cast<u16>(kTailBytes));
    t[7] = kTailType;
}

/// Writes an entry at a byte of a block: the inode, the length, the name and the type.
void write_entry(std::span<u8> block, usize at, u32 inode, usize rec_len, std::string_view name, u8 type,
                 u32 block_bytes) noexcept {
    put_le32(&block[at], inode);
    put_le16(&block[at + 4], rec_len_raw(rec_len, block_bytes));
    block[at + 6] = static_cast<u8>(name.size());
    block[at + 7] = type;
    std::copy(name.begin(), name.end(), block.begin() + static_cast<std::ptrdiff_t>(at + kEntryHead));
}

/// Puts a new entry in the first gap of a directory block that has room: an unused entry, or the slack after the
/// name of an entry. The block ends at top (before the checksum tail). It gives false when no gap has room.
bool insert_entry(std::span<u8> block, usize top, u32 inode, std::string_view name, u8 type, u32 block_bytes) noexcept {
    const usize need = entry_bytes(name.size());
    usize at = 0;
    while (at + kEntryHead <= top) {
        const usize rec = rec_len_of(le16(&block[at + 4]), block_bytes);
        if (rec < kEntryHead || at + rec > top) {
            return false;
        }
        const usize used = le32(&block[at]) == 0 ? 0 : entry_bytes(block[at + 6]);
        if (rec >= used + need) {
            if (used == 0) {
                write_entry(block, at, inode, rec, name, type, block_bytes);
            } else {
                put_le16(&block[at + 4], rec_len_raw(used, block_bytes));
                write_entry(block, at + used, inode, rec - used, name, type, block_bytes);
            }
            return true;
        }
        at += rec;
    }
    return false;
}

}  // namespace

/// Finds the run of the folder that holds the logical block.
u64 ExtChecker::physical(const Directory& dir, u64 logical) noexcept {
    for (const auto& r : dir.runs) {
        if (logical >= r.logical && logical < r.logical + r.count) {
            return r.start + (logical - r.logical);
        }
    }
    return 0;
}

/// Reads the blocks of each directory in the order of their logical numbers. A hashed folder first gets its index
/// checked; in the repair mode an index that is not valid, or names that are not in the leaf of their hash, make the
/// repair remove the index.
void ExtChecker::check_directories() {
    std::vector<u8> block(bs_);
    usize done = 0;
    for (const auto& dir : dirs_) {
        if (stopped()) {
            return;
        }
        progress(0.6 + 0.3 * static_cast<f64>(done++) / static_cast<f64>(dirs_.size()));
        HashRanges ranges;
        bool hashed = false;
        if (dir.indexed) {
            if (check_htree(dir, ranges)) {
                hashed = !dir.encrypted && !dir.casefold && dx_kind_ < ext::dx::siphash;
            } else if (repairing()) {
                deindex(dir, "htree-invalid");
            }
        }
        need_deindex_ = false;
        std::unordered_set<std::string> names;
        bool first_seen = false;
        for (const auto& run : dir.runs) {
            for (u64 i = 0; i < run.count; ++i) {
                const u64 at = run.start + i;
                if (!read(block_offset(at), block).ok()) {
                    add(FindingLevel::problem, "dir-read",
                        "A block of the folder " + describe(dir.number) + " cannot be read", block_offset(at));
                    continue;
                }
                first_seen = first_seen || run.logical + i == 0;
                if (check_dir_block(dir, run.logical + i, at, block, names, hashed ? &ranges : nullptr)) {
                    csum_->set_dir_block(block, dir.seed);
                    (void)patch(block_offset(at), block);
                }
            }
        }
        if (need_deindex_ && repairing()) {
            deindex(dir, "htree-hash");
        }
        if (!first_seen) {
            add(FindingLevel::problem, "dot-entry", "The folder " + describe(dir.number) + " has no first block", 0);
        }
    }
}

/// Reads the root of the index in block 0, then each index node, as the kernel finds the leaf of a hash: each entry
/// covers the hashes from its own hash to the hash of the next entry.
bool ExtChecker::check_htree(const Directory& dir, HashRanges& ranges) {
    const auto invalid = [&](const std::string& why) {
        add(FindingLevel::problem, "htree-invalid", "The htree index of the folder " + describe(dir.number) + " " + why,
            0);
        return false;
    };
    u64 mapped = 0;
    for (const auto& r : dir.runs) {
        mapped = std::max(mapped, r.logical + r.count);
    }
    std::vector<u8> root(bs_);
    const u64 root_block = physical(dir, 0);
    if (root_block == 0 || !read(block_offset(root_block), root).ok()) {
        return invalid("has no root block");
    }
    if (le16(&root[4]) != 12 || rec_len_of(le16(&root[16]), bs_) != bs_ - 12 || le32(&root[24]) != 0 || root[29] != 8) {
        return invalid("has a root that is not valid");
    }
    const u32 levels = root[30];
    const u32 max_levels = (incompat_ & feature::incompat_largedir) != 0 ? 3U : 2U;
    if (levels >= max_levels) {
        return invalid("has " + std::to_string(levels + 1) + " levels");
    }
    dx_kind_ = root[28];
    if (dx_kind_ <= ext::dx::tea) {
        dx_kind_ += hash_unsigned_;
    }
    if (dx_kind_ > ext::dx::siphash) {
        return invalid("has the hash kind " + std::to_string(root[28]) + ", which is not known");
    }
    const usize tail = csum_->metadata() ? 8 : 0;
    // Each node: the count and the limit, then the entries (hash, block); entry 0 has no hash.
    const auto walk = [&](auto& self, std::span<const u8> node, usize at, usize limit, u32 level, u64 lo,
                          u64 hi) -> bool {
        const usize count = le16(&node[at + 2]);
        if (le16(&node[at]) != limit || count == 0 || count > limit) {
            return invalid("has a node with the count " + std::to_string(count) + " and the limit " +
                           std::to_string(le16(&node[at])));
        }
        u64 previous = lo;
        for (usize i = 0; i < count; ++i) {
            const u8* e = &node[at + 8 * i];
            const u64 hash = i == 0 ? lo : le32(e);
            const u64 block = le32(e + 4) & 0x0FFFFFFFU;
            if ((hash & ~u64{1}) < previous) {
                return invalid("has hashes that are not in order");
            }
            previous = hash & ~u64{1};
            const u64 next = i + 1 < count ? le32(e + 8) : hi;
            const u64 end = i + 1 < count ? (next & ~u64{1}) + (next & 1U) : hi;
            if (block == 0 || block >= mapped) {
                return invalid("names block " + std::to_string(block) + ", which the folder does not have");
            }
            if (level < levels) {
                std::vector<u8> child(bs_);
                const u64 at_block = physical(dir, block);
                if (at_block == 0 || !read(block_offset(at_block), child).ok() || le32(child.data()) != 0 ||
                    rec_len_of(le16(&child[4]), bs_) != bs_) {
                    return invalid("names block " + std::to_string(block) + ", which is not an index node");
                }
                if (!self(self, child, 8, (bs_ - 8 - tail) / 8, level + 1, hash & ~u64{1}, end)) {
                    return false;
                }
            } else if (!ranges.try_emplace(block, hash & ~u64{1}, end).second) {
                return invalid("names block " + std::to_string(block) + " twice");
            }
        }
        return true;
    };
    return walk(walk, root, 32, (bs_ - 32 - tail) / 8, 0, 0, kHashEnd);
}

/// Checks the checksum of the block, then each entry: its length, its inode, its type and its name. In the repair
/// mode an entry that is not valid gets the inode 0 (the system skips it), and a duplicate name gets a new name.
bool ExtChecker::check_dir_block(const Directory& dir, u64 logical, u64 block, std::span<u8> bytes,
                                 std::unordered_set<std::string>& names, const HashRanges* ranges) {
    const u64 offset = block_offset(block);
    bool changed = false;
    if (csum_->metadata()) {
        std::vector<u8> copy(bytes.begin(), bytes.end());
        csum_->set_dir_block(copy, dir.seed);
        if (!std::equal(copy.begin(), copy.end(), bytes.begin())) {
            add(FindingLevel::problem, "dir-checksum",
                "Block " + std::to_string(logical) + " of the folder " + describe(dir.number) +
                    " has a checksum that does not agree",
                offset);
            if (repairing()) {
                changed = true;
                fix("dir-checksum",
                    "Set the checksum of block " + std::to_string(logical) + " of the folder " + describe(dir.number),
                    offset);
            }
        }
    }
    const bool filetype = (incompat_ & feature::incompat_filetype) != 0;
    const auto drop = [&](usize at, std::string_view code, const std::string& what) {
        if (repairing()) {
            put_le32(&bytes[at], 0);
            changed = true;
            fix(code, "Removed " + what + " from the folder " + describe(dir.number), offset + at);
        }
        return repairing();
    };
    const std::pair<u64, u64>* range = nullptr;
    if (ranges != nullptr && logical != 0) {
        if (const auto it = ranges->find(logical); it != ranges->end()) {
            range = &it->second;
        }
    }
    usize at = 0;
    usize index = 0;
    while (at + kEntryHead <= bytes.size()) {
        u32 target = le32(&bytes[at]);
        const usize rec_len = rec_len_of(le16(&bytes[at + 4]), bs_);
        const usize name_len = bytes[at + 6];
        const u8 type = bytes[at + 7];
        if (rec_len < kEntryHead || rec_len % 4 != 0 || at + rec_len > bytes.size() ||
            (target != 0 && kEntryHead + name_len > rec_len)) {
            add(FindingLevel::problem, "dir-entry",
                "Block " + std::to_string(logical) + " of the folder " + describe(dir.number) +
                    " has an entry with a length that is not valid at byte " + std::to_string(at),
                offset + at);
            if (repairing()) {
                // The rest of the block becomes one unused entry; the files of its names go to lost+found later.
                const usize top = csum_->metadata() ? bytes.size() - kTailBytes : bytes.size();
                if (at >= top) {
                    write_tail(bytes);
                } else {
                    write_entry(bytes, at, 0, top - at, {}, 0, bs_);
                    if (csum_->metadata()) {
                        write_tail(bytes);
                    }
                }
                changed = true;
                fix("dir-entry",
                    "Removed the entries from byte " + std::to_string(at) + " of block " + std::to_string(logical) +
                        " of the folder " + describe(dir.number),
                    offset + at);
            }
            return changed;
        }
        std::string name(reinterpret_cast<const char*>(&bytes[at + kEntryHead]), name_len);
        const bool tail = target == 0 && rec_len == 12 && name_len == 0 && type == kTailType;
        bool dot = name == ".";
        bool dotdot = name == "..";
        if (logical == 0 && index < 2) {
            const bool want_dot = index == 0;
            if ((want_dot && (!dot || target != dir.number)) || (!want_dot && (!dotdot || target == 0))) {
                add(FindingLevel::problem, "dot-entry",
                    "The folder " + describe(dir.number) + " does not start with \".\" (itself) and \"..\"",
                    offset + at);
                if (repairing() && rec_len >= entry_bytes(2)) {
                    // A name that was here goes to lost+found later; ".." gets the parent in pass 3.
                    name = want_dot ? "." : "..";
                    target = want_dot ? dir.number : kRootInode;
                    write_entry(bytes, at, target, rec_len, name, filetype ? 2 : 0, bs_);
                    dot = want_dot;
                    dotdot = !want_dot;
                    changed = true;
                    fix("dot-entry", "Wrote the \"" + name + "\" entry of the folder " + describe(dir.number),
                        offset + at);
                }
            }
            if (!want_dot && dotdot) {
                dotdot_[dir.number] = target;
                dotdot_at_[dir.number] = EntryAt{dir.number, block, static_cast<u32>(at)};
            }
        } else if ((dot || dotdot) && target != 0) {
            add(FindingLevel::problem, "dir-entry-name",
                "The folder " + describe(dir.number) + " has a \"" + name + "\" entry that is not at its start",
                offset + at);
            if (drop(at, "dir-entry-name", "a \"" + name + "\" entry that is not at the start")) {
                target = 0;
            }
        }
        ++index;
        if (target != 0 && !tail) {
            ++report_.stats.index_entries;
            if (target > inodes_ || (target < first_ino_ && target != kRootInode)) {
                add(FindingLevel::problem, "dir-entry-inode",
                    "The entry \"" + name + "\" of the folder " + describe(dir.number) + " names inode " +
                        std::to_string(target) + ", which is not valid",
                    offset + at);
                drop(at, "dir-entry-inode", "the entry \"" + name + "\", which names an inode that is not valid");
                at += rec_len;
                continue;
            }
            const InodeFacts& f = facts_[target];
            if (const u32 g = (target - 1) / ipg_;
                csum_->groups() && group_ok_[g] && (target - 1) % ipg_ >= initialized_inodes(g)) {
                // e2fsck: the count of unused inodes of the group is wrong; the next pass reads the inode.
                add(FindingLevel::problem, "inode-uninit",
                    "The entry \"" + name + "\" of the folder " + describe(dir.number) + " names inode " +
                        std::to_string(target) + ", which is in the part of the inode table of group " +
                        std::to_string(g) + " that is not initialized",
                    offset + at);
                if (repairing()) {
                    u8* d = &gdt_[usize{g} * desc_size_];
                    const u32 unused = ipg_ - ((target - 1) % ipg_ + 1);
                    put_le16(d + ext::gd::itable_unused_lo, static_cast<u16>(unused));
                    if (desc_size_ >= 64) {
                        put_le16(d + ext::gd::itable_unused_hi, static_cast<u16>(unused >> 16U));
                    }
                    // The write of the inode bitmap clears INODE_UNINIT and starts the bitmap from zeros.
                    inode_bitmap_dirty_[g] = true;
                    group_dirty_[g] = true;
                    rescan_ = true;
                    fix("inode-uninit",
                        "Set the unused inodes of group " + std::to_string(g) + " to " + std::to_string(unused) +
                            ", so that inode " + std::to_string(target) + " is read",
                        offset + at);
                }
                at += rec_len;
                continue;
            }
            if (!f.in_bitmap) {
                const bool live = f.mode != 0 && f.links != 0;
                add(FindingLevel::problem, live ? "inode-bitmap-free-in-use" : "dir-entry-dangling",
                    "The entry \"" + name + "\" of the folder " + describe(dir.number) + " names inode " +
                        std::to_string(target) +
                        (live ? ", which the inode bitmap gives as free" : ", which is not in use"),
                    offset + at);
                if (live && repairing()) {
                    mark_inode(target, true);
                    rescan_ = true;
                    fix("inode-bitmap-free-in-use", "Marked inode " + std::to_string(target) + " as used", 0);
                } else if (!live && drop(at, "dir-entry-dangling", "the entry \"" + name + "\" of a deleted inode")) {
                    at += rec_len;
                    continue;
                }
            }
            if (!dot && !dotdot && f.in_bitmap && type_of(f.mode) == kTypeDir) {
                if (const auto it = parent_.find(target); it != parent_.end()) {
                    add(FindingLevel::problem, "dir-hard-link",
                        "The folder of inode " + std::to_string(target) +
                            " is in two folders: " + describe(it->second) + " and " + describe(dir.number),
                        offset + at);
                    if (drop(at, "dir-hard-link", "the second entry \"" + name + "\" of a folder")) {
                        at += rec_len;
                        continue;
                    }
                }
            }
            ++refs_[target];
            if (filetype && f.in_bitmap && type != entry_type_of(f.mode)) {
                add(FindingLevel::warning, "dir-entry-type",
                    "The entry \"" + name + "\" of the folder " + describe(dir.number) + " gives the file type " +
                        std::to_string(type) + ", but inode " + std::to_string(target) + " has the type " +
                        std::to_string(entry_type_of(f.mode)),
                    offset + at);
                if (repairing()) {
                    bytes[at + 7] = entry_type_of(f.mode);
                    changed = true;
                    fix("dir-entry-type",
                        "Set the file type of the entry \"" + name + "\" of the folder " + describe(dir.number),
                        offset + at + 7);
                }
            }
            if (!dot && !dotdot) {
                if (name_len == 0 ||
                    (!dir.encrypted && (name.find('/') != std::string::npos || name.find('\0') != std::string::npos))) {
                    add(FindingLevel::warning, "dir-entry-name",
                        "The folder " + describe(dir.number) + " has an entry with a name that is not valid",
                        offset + at);
                    if (repairing() && name_len != 0) {
                        std::replace(name.begin(), name.end(), '/', '.');
                        std::replace(name.begin(), name.end(), '\0', '.');
                        std::copy(name.begin(), name.end(), bytes.begin() + static_cast<std::ptrdiff_t>(at + 8));
                        changed = true;
                        need_deindex_ = true;
                        fix("dir-entry-name",
                            "Changed the characters \"/\" and NUL of a name of the folder " + describe(dir.number) +
                                " to \".\"",
                            offset + at);
                    }
                }
                if (!names.insert(name).second) {
                    add(FindingLevel::problem, "name-duplicate",
                        "The folder " + describe(dir.number) + " has two entries with the name \"" + name + "\"",
                        offset + at);
                    if (repairing()) {
                        // The name keeps its length: its end becomes "~N" with the first N that is free.
                        std::string fresh;
                        for (u32 n = 0; n < 1000 && fresh.empty(); ++n) {
                            const std::string end = "~" + std::to_string(n);
                            if (end.size() < name.size()) {
                                const std::string candidate = name.substr(0, name.size() - end.size()) + end;
                                if (!names.contains(candidate)) {
                                    fresh = candidate;
                                }
                            }
                        }
                        if (!fresh.empty()) {
                            std::copy(fresh.begin(), fresh.end(),
                                      bytes.begin() + static_cast<std::ptrdiff_t>(at + kEntryHead));
                            names.insert(fresh);
                            changed = true;
                            need_deindex_ = true;
                            fix("name-duplicate",
                                "Gave the name \"" + fresh + "\" to the second entry \"" + name + "\" of the folder " +
                                    describe(dir.number),
                                offset + at);
                            name = fresh;
                        } else if (drop(at, "name-duplicate", "the second entry \"" + name + "\"")) {
                            --refs_[target];
                            at += rec_len;
                            continue;
                        }
                    }
                }
                if (range != nullptr && ranges != nullptr) {
                    const auto hash =
                        ext::dx_hash(std::span<const u8>(reinterpret_cast<const u8*>(name.data()), name.size()),
                                     dx_kind_, hash_seed_);
                    if (hash && (*hash < range->first || *hash >= range->second)) {
                        add(FindingLevel::problem, "htree-hash",
                            "The name \"" + name + "\" of the folder " + describe(dir.number) +
                                " is not in the leaf block of its hash",
                            offset + at);
                        need_deindex_ = true;
                    }
                } else if (ranges != nullptr && logical != 0) {
                    add(FindingLevel::problem, "htree-invalid",
                        "Block " + std::to_string(logical) + " of the folder " + describe(dir.number) +
                            " has names, but the htree index does not name it",
                        offset + at);
                    need_deindex_ = true;
                }
                names_.try_emplace(target, dir.number, name);
                if (f.in_bitmap && type_of(f.mode) == kTypeDir && parent_.try_emplace(target, dir.number).second) {
                    children_[dir.number].push_back(target);
                    parent_at_[target] = EntryAt{dir.number, block, static_cast<u32>(at)};
                }
            }
        }
        at += rec_len;
    }
    return changed;
}

/// Walks the folders from the root with a queue; a folder that the walk does not reach is cut off from the tree. In
/// the repair mode the first folder of each cut-off branch goes to lost+found, and a ".." entry gets the parent.
void ExtChecker::check_tree() {
    std::unordered_set<u32> reached{kRootInode};
    std::deque<u32> queue{kRootInode};
    while (!queue.empty()) {
        const u32 at = queue.front();
        queue.pop_front();
        const auto it = children_.find(at);
        if (it == children_.end()) {
            continue;
        }
        for (const u32 child : it->second) {
            if (reached.insert(child).second) {
                queue.push_back(child);
            }
        }
    }
    const auto set_dotdot = [&](u32 dir, u32 parent) {
        const auto at = dotdot_at_.find(dir);
        if (at == dotdot_at_.end()) {
            return;
        }
        edit_block(at->second.block, BlockKind::directory, dirs_[dir_index_[dir]].seed,
                   [&](std::span<u8> b) { put_le32(&b[at->second.at], parent); });
        fix("dot-entry", "Set the \"..\" entry of the folder " + describe(dir) + " to inode " + std::to_string(parent),
            block_offset(at->second.block) + at->second.at);
    };
    std::unordered_set<u32> moved;
    for (const auto& dir : dirs_) {
        if (!reached.contains(dir.number)) {
            add(FindingLevel::problem, "unreachable",
                "No path of folders from the root reaches the folder " + describe(dir.number), 0);
            if (!repairing()) {
                continue;
            }
            // Go up to the first folder of the branch: a folder without a parent, or the folder that closes a loop.
            std::unordered_set<u32> seen{dir.number};
            u32 top = dir.number;
            while (true) {
                const auto up = parent_.find(top);
                if (up == parent_.end() || !seen.insert(up->second).second) {
                    break;
                }
                top = up->second;
            }
            if (!moved.insert(top).second || find_lost_found() == 0) {
                continue;
            }
            if (const auto entry = parent_at_.find(top); entry != parent_at_.end()) {
                // The folder closes a loop: its old entry goes, so that it has one parent.
                const EntryAt e = entry->second;
                edit_block(e.block, BlockKind::directory, dirs_[dir_index_[e.dir]].seed,
                           [&](std::span<u8> b) { put_le32(&b[e.at], 0); });
                fix("unreachable",
                    "Removed the entry of the folder " + describe(top) + " from " + describe(e.dir) +
                        ", which is in a loop of folders",
                    block_offset(e.block) + e.at);
            }
            if (reconnect(top, "unreachable")) {
                set_dotdot(top, lost_found_);
            }
            continue;
        }
        const u32 want = dir.number == kRootInode ? kRootInode : parent_[dir.number];
        if (const auto dd = dotdot_.find(dir.number); dd != dotdot_.end() && dd->second != want) {
            add(FindingLevel::problem, "dot-entry",
                "The \"..\" entry of the folder " + describe(dir.number) + " names inode " +
                    std::to_string(dd->second) + ", not its parent " + std::to_string(want),
                0);
            if (repairing()) {
                set_dotdot(dir.number, want);
            }
        }
    }
}

/// Compares each link count with the entries that name the inode; DIR_NLINK lets a large folder have 1. In the
/// repair mode the link count becomes the count of entries, a file that no folder names goes to lost+found, and an
/// inode without links and entries is freed.
void ExtChecker::check_links() {
    const bool dir_nlink = (ro_ & feature::ro_dir_nlink) != 0;
    const auto now = static_cast<u32>(std::time(nullptr));
    const auto set_dtime = [&](u32 n, u32 value, std::string_view code, const std::string& why) {
        if (repairing()) {
            edit_inode(n, [value](std::span<u8> b) { put_le32(&b[ino::dtime], value); });
            facts_[n].dtime = value;
            fix(code, "Set the delete time of inode " + std::to_string(n) + (value == 0 ? " to 0: " : ": ") + why,
                inode_offset(n) + ino::dtime);
        }
    };
    for (u32 n = 1; n <= inodes_; ++n) {
        const InodeFacts& f = facts_[n];
        if (n >= first_ino_ && !orphans_.contains(n)) {
            // e2fsck reads the delete time of each inode: a small value is a link of a lost orphan list.
            if (f.dtime != 0 && f.dtime < inodes_) {
                add(FindingLevel::warning, "inode-orphan-dtime",
                    "Inode " + std::to_string(n) + " has a delete time that is a link of an orphan list", 0);
                set_dtime(n, f.links != 0 ? 0 : std::max(now, 1U), "inode-orphan-dtime",
                          "it was on a lost orphan list");
            } else if (!f.in_bitmap && f.links == 0 && f.mode != 0 && f.dtime == 0) {
                add(FindingLevel::warning, "inode-zero-dtime",
                    "Inode " + std::to_string(n) + " is free, but has no delete time", 0);
                set_dtime(n, std::max(now, 1U), "inode-zero-dtime", "it is free");
            } else if (f.in_bitmap && f.links != 0 && f.dtime != 0) {
                add(FindingLevel::warning, "inode-dtime",
                    "Inode " + std::to_string(n) + " is in use, but has a delete time", 0);
                set_dtime(n, 0, "inode-dtime", "it is in use");
            }
            if (!f.in_bitmap && f.links != 0 && refs_[n] == 0) {
                // The bitmap gives the inode as free and no folder names it: e2fsck would read it as in use.
                add(FindingLevel::warning, "inode-free-links",
                    "Inode " + std::to_string(n) + " is free in the bitmap, but has the link count " +
                        std::to_string(f.links),
                    0);
                if (repairing()) {
                    clear_inode(n, "inode-free-links", "the bitmap gives it as free and no folder names it");
                }
            }
        }
        if (!f.in_bitmap || (n < first_ino_ && n != kRootInode) || f.mode == 0) {
            continue;
        }
        const u32 refs = refs_[n];
        if (refs == 0) {
            if (orphans_.contains(n)) {
                continue;
            }
            if (f.links != 0) {
                add(FindingLevel::problem, "unattached",
                    "Inode " + std::to_string(n) + " is in use, but no folder names it", 0);
                if (repairing()) {
                    (void)reconnect(n, "unattached");
                }
            } else if (repairing()) {
                clear_inode(n, "inode-unlinked", "no folder names it and its link count is 0");
            }
            continue;
        }
        if (f.links == refs || (dir_nlink && type_of(f.mode) == kTypeDir && f.links == 1 && refs > kMaxLinks)) {
            continue;
        }
        // A count below the names frees the inode while names still point to it; a count above only wastes it.
        add(f.links < refs ? FindingLevel::problem : FindingLevel::warning, "link-count",
            describe(n) + " has the link count " + std::to_string(f.links) + ", but " + std::to_string(refs) +
                " entries name it",
            0);
        if (repairing()) {
            const auto links = static_cast<u16>(dir_nlink && refs > kMaxLinks ? 1U : std::min<u32>(refs, kMaxLinks));
            edit_inode(n, [links](std::span<u8> b) {
                put_le16(&b[ino::links_count], links);
                put_le32(&b[ino::dtime], 0);
            });
            fix(f.links == 0 ? "inode-unlinked" : "link-count",
                "Set the link count of " + describe(n) + " to " + std::to_string(links), inode_offset(n));
        }
    }
}

/// Looks for a folder with the name "lost+found" in the root the first time.
u32 ExtChecker::find_lost_found() {
    if (lost_found_ == 0) {
        if (const auto kids = children_.find(kRootInode); kids != children_.end()) {
            for (const u32 c : kids->second) {
                if (const auto n = names_.find(c);
                    n != names_.end() && n->second.second == "lost+found" && dir_index_.contains(c)) {
                    lost_found_ = c;
                    break;
                }
            }
        }
    }
    return lost_found_;
}

/// Finds the first block of lost+found with room for the name "#N".
bool ExtChecker::reconnect(u32 number, std::string_view code) {
    if (find_lost_found() == 0 || lost_found_ == number) {
        return false;
    }
    const Directory& dir = dirs_[dir_index_[lost_found_]];
    const std::string name = "#" + std::to_string(number);
    const u8 type = (incompat_ & feature::incompat_filetype) != 0 ? entry_type_of(facts_[number].mode) : 0;
    const usize top = csum_->metadata() ? bs_ - kTailBytes : bs_;
    std::vector<u8> block(bs_);
    for (const auto& run : dir.runs) {
        for (u64 i = 0; i < run.count; ++i) {
            const u64 at = run.start + i;
            if (!read(block_offset(at), block).ok() || !insert_entry(block, top, number, name, type, bs_)) {
                continue;
            }
            edit_block(at, BlockKind::directory, dir.seed,
                       [&](std::span<u8> b) { (void)insert_entry(b, top, number, name, type, bs_); });
            fix(code, "Connected " + describe(number) + " to lost+found as \"" + name + "\"", block_offset(at));
            if (dir.indexed) {
                deindex(dir, code);
            }
            return true;
        }
    }
    return false;
}

/// Clears the index flag of the inode. With metadata checksums each index block becomes a block of entries with a
/// checksum tail: the root keeps "." and "..", and an index node keeps its one unused entry.
void ExtChecker::deindex(const Directory& dir, std::string_view code) {
    if (!dir.indexed || !deindexed_.insert(dir.number).second) {
        return;
    }
    edit_inode(dir.number, [](std::span<u8> b) { put_le32(&b[ino::flags], le32(&b[ino::flags]) & ~ino::flag_index); });
    if (csum_->metadata()) {
        std::vector<u8> block(bs_);
        for (const auto& run : dir.runs) {
            for (u64 i = 0; i < run.count; ++i) {
                const u64 at = run.start + i;
                if (!read(block_offset(at), block).ok()) {
                    continue;
                }
                const bool root =
                    run.logical + i == 0 && le16(&block[4]) == 12 && rec_len_of(le16(&block[16]), bs_) == bs_ - 12;
                const bool node = le32(block.data()) == 0 && rec_len_of(le16(&block[4]), bs_) == bs_;
                if (!root && !node) {
                    continue;
                }
                edit_block(at, BlockKind::directory, dir.seed, [&](std::span<u8> b) {
                    const usize field = root ? 16 : 4;
                    put_le16(&b[field], rec_len_raw(bs_ - (root ? 12 : 0) - kTailBytes, bs_));
                    write_tail(b);
                });
            }
        }
    }
    fix(code,
        "Removed the htree index of the folder " + describe(dir.number) + ": the system reads its entries in order",
        inode_offset(dir.number) + ino::flags);
}

}  // namespace dc::fs::detail
