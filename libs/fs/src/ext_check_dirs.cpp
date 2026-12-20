// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

/// @file
/// Passes 2, 3 and 4 of the ext checker: each entry of each directory block, the folder tree from the root, and the
/// link count of each inode against the entries that name it.

#include "ext_checker.hpp"
#include "le_bytes.hpp"

#include <algorithm>
#include <deque>

namespace dc::fs::detail {

namespace {

namespace feature = ext::feature;

/// The root folder.
constexpr u32 kRootInode = 2;
/// The file types of the mode.
constexpr u16 kTypeDir = 0x4000;
/// The bytes of the head of a directory entry.
constexpr usize kEntryHead = 8;
/// The file type of the checksum tail entry.
constexpr u8 kTailType = 0xDE;
/// The most links that a folder counts with DIR_NLINK; a folder with more has the link count 1.
constexpr u32 kMaxLinks = 65000;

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

}  // namespace

/// Reads the blocks of each directory in the order of their logical numbers.
void ExtChecker::check_directories() {
    std::vector<u8> block(bs_);
    usize done = 0;
    for (const auto& dir : dirs_) {
        if (stopped()) {
            return;
        }
        progress(0.6 + 0.3 * static_cast<f64>(done++) / static_cast<f64>(dirs_.size()));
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
                check_dir_block(dir, run.logical + i, at, block, names);
            }
        }
        if (!first_seen) {
            add(FindingLevel::problem, "dot-entry", "The folder " + describe(dir.number) + " has no first block", 0);
        }
    }
}

/// Checks the checksum of the block, then each entry: its length, its inode, its type and its name.
void ExtChecker::check_dir_block(const Directory& dir, u64 logical, u64 block, std::span<u8> bytes,
                                 std::unordered_set<std::string>& names) {
    const u64 offset = block_offset(block);
    if (csum_->metadata()) {
        std::vector<u8> copy(bytes.begin(), bytes.end());
        csum_->set_dir_block(copy, dir.seed);
        if (!std::equal(copy.begin(), copy.end(), bytes.begin())) {
            add(FindingLevel::problem, "dir-checksum",
                "Block " + std::to_string(logical) + " of the folder " + describe(dir.number) +
                    " has a checksum that does not agree",
                offset);
        }
    }
    usize at = 0;
    usize index = 0;
    while (at + kEntryHead <= bytes.size()) {
        const u32 target = le32(&bytes[at]);
        const usize rec_len = rec_len_of(le16(&bytes[at + 4]), bs_);
        const usize name_len = bytes[at + 6];
        const u8 type = bytes[at + 7];
        if (rec_len < kEntryHead || rec_len % 4 != 0 || at + rec_len > bytes.size() ||
            (target != 0 && kEntryHead + name_len > rec_len)) {
            add(FindingLevel::problem, "dir-entry",
                "Block " + std::to_string(logical) + " of the folder " + describe(dir.number) +
                    " has an entry with a length that is not valid at byte " + std::to_string(at),
                offset + at);
            return;
        }
        const std::string name(reinterpret_cast<const char*>(&bytes[at + kEntryHead]), name_len);
        const bool tail = target == 0 && rec_len == 12 && name_len == 0 && type == kTailType;
        const bool dot = name == ".";
        const bool dotdot = name == "..";
        if (logical == 0 && index < 2) {
            const bool want_dot = index == 0;
            if ((want_dot && (!dot || target != dir.number)) || (!want_dot && (!dotdot || target == 0))) {
                add(FindingLevel::problem, "dot-entry",
                    "The folder " + describe(dir.number) + " does not start with \".\" (itself) and \"..\"",
                    offset + at);
            }
            if (!want_dot && dotdot) {
                dotdot_[dir.number] = target;
            }
        } else if ((dot || dotdot) && target != 0) {
            add(FindingLevel::problem, "dir-entry-name",
                "The folder " + describe(dir.number) + " has a \"" + name + "\" entry that is not at its start",
                offset + at);
        }
        ++index;
        if (target != 0 && !tail) {
            ++report_.stats.index_entries;
            if (target > inodes_ || (target < first_ino_ && target != kRootInode)) {
                add(FindingLevel::problem, "dir-entry-inode",
                    "The entry \"" + name + "\" of the folder " + describe(dir.number) + " names inode " +
                        std::to_string(target) + ", which is not valid",
                    offset + at);
            } else {
                const InodeFacts& f = facts_[target];
                if (!f.in_bitmap) {
                    const bool live = f.mode != 0 && f.links != 0;
                    add(FindingLevel::problem, live ? "inode-bitmap-free-in-use" : "dir-entry-dangling",
                        "The entry \"" + name + "\" of the folder " + describe(dir.number) + " names inode " +
                            std::to_string(target) +
                            (live ? ", which the inode bitmap gives as free" : ", which is not in use"),
                        offset + at);
                }
                ++refs_[target];
                if ((incompat_ & feature::incompat_filetype) != 0 && f.in_bitmap && type != entry_type_of(f.mode)) {
                    add(FindingLevel::warning, "dir-entry-type",
                        "The entry \"" + name + "\" of the folder " + describe(dir.number) + " gives the file type " +
                            std::to_string(type) + ", but inode " + std::to_string(target) + " has the type " +
                            std::to_string(entry_type_of(f.mode)),
                        offset + at);
                }
                if (!dot && !dotdot) {
                    if (name_len == 0 || (!dir.encrypted && (name.find('/') != std::string::npos ||
                                                             name.find('\0') != std::string::npos))) {
                        add(FindingLevel::warning, "dir-entry-name",
                            "The folder " + describe(dir.number) + " has an entry with a name that is not valid",
                            offset + at);
                    }
                    if (!names.insert(name).second) {
                        add(FindingLevel::problem, "name-duplicate",
                            "The folder " + describe(dir.number) + " has two entries with the name \"" + name + "\"",
                            offset + at);
                    }
                    names_.try_emplace(target, dir.number, name);
                    if (f.in_bitmap && type_of(f.mode) == kTypeDir) {
                        if (const auto [it, added] = parent_.try_emplace(target, dir.number); !added) {
                            add(FindingLevel::problem, "dir-hard-link",
                                "The folder of inode " + std::to_string(target) +
                                    " is in two folders: " + describe(it->second) + " and " + describe(dir.number),
                                offset + at);
                        } else {
                            children_[dir.number].push_back(target);
                        }
                    }
                }
            }
        }
        at += rec_len;
    }
}

/// Walks the folders from the root with a queue; a folder that the walk does not reach is cut off from the tree.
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
    for (const auto& dir : dirs_) {
        if (!reached.contains(dir.number)) {
            add(FindingLevel::problem, "unreachable",
                "No path of folders from the root reaches the folder " + describe(dir.number), 0);
            continue;
        }
        const u32 want = dir.number == kRootInode ? kRootInode : parent_[dir.number];
        if (const auto dd = dotdot_.find(dir.number); dd != dotdot_.end() && dd->second != want) {
            add(FindingLevel::problem, "dot-entry",
                "The \"..\" entry of the folder " + describe(dir.number) + " names inode " +
                    std::to_string(dd->second) + ", not its parent " + std::to_string(want),
                0);
        }
    }
}

/// Compares each link count with the entries that name the inode; DIR_NLINK lets a large folder have 1.
void ExtChecker::check_links() {
    const bool dir_nlink = (ro_ & feature::ro_dir_nlink) != 0;
    for (u32 n = 1; n <= inodes_; ++n) {
        const InodeFacts& f = facts_[n];
        if (!f.in_bitmap || (n < first_ino_ && n != kRootInode) || f.mode == 0) {
            continue;
        }
        const u32 refs = refs_[n];
        if (refs == 0) {
            if (f.links != 0 && !orphans_.contains(n)) {
                add(FindingLevel::problem, "unattached",
                    "Inode " + std::to_string(n) + " is in use, but no folder names it", 0);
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
    }
}

}  // namespace dc::fs::detail
