// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

/// @file
/// The repair mode of the HFS+ checker: the forks of catalog file records, the folder and thread records, lost+found,
/// the copies of shared extents, and the volume header with its backup. The changes follow fsck_hfs; the phases that
/// find the damage are in hfsplus_check.cpp and hfs_checker.cpp, and the B-tree rebuild is in hfs_repair.cpp.

#include "hfs_checker.hpp"
#include "le_bytes.hpp"

#include <algorithm>
#include <bit>
#include <ctime>

namespace dc::fs::detail {

namespace {

using namespace hfsplus;

/// The seconds from 1904-01-01 (HFS+ dates) to 1970-01-01.
constexpr u64 kMacEpoch = 2082844800;
/// The mode of lost+found: a folder, rwxr-xr-x.
constexpr u16 kLostFoundMode = 040755;
/// The bytes of a folder record.
constexpr usize kFolderBytes = 88;

/// Gives the UTF-16BE bytes of ASCII text.
std::string utf16be(std::string_view text) {
    std::string out;
    for (const char c : text) {
        out += '\0';
        out += c;
    }
    return out;
}

/// Gives a catalog key: the key length, the parent ID and the name (UTF-16BE bytes).
std::vector<u8> catalog_key(u32 parent, const std::string& name) {
    std::vector<u8> key(8 + name.size());
    put_be16(key.data(), static_cast<u16>(6 + name.size()));
    put_be32(key.data() + 2, parent);
    put_be16(key.data() + 6, static_cast<u16>(name.size() / 2));
    std::copy(name.begin(), name.end(), key.begin() + 8);
    return key;
}

/// Gives the date of now in the HFS+ format.
u32 mac_now() {
    return static_cast<u32>(static_cast<u64>(std::time(nullptr)) + kMacEpoch);
}

}  // namespace

/// Makes the checker for repair_volume().
std::unique_ptr<VolumeChecker> make_hfsplus_checker(BlockSource& source, const CheckOptions& options) {
    return std::make_unique<HfsPlusChecker>(source, options);
}

/// The fork data has eight descriptors; the overflow records of the fork follow in the order of their first block.
std::vector<HfsPlusChecker::ExtentSlot> HfsPlusChecker::extent_slots(u32 cnid, u8 fork) const {
    std::vector<ExtentSlot> slots;
    const auto ref = fork_refs_.find({cnid, fork});
    if (ref == fork_refs_.end() || ref->second.record >= catalog_.records.size()) {
        return slots;
    }
    u64 file_block = 0;
    /// Adds the eight descriptors of a record from a byte offset of its data.
    const auto add_record_slots = [&](const BTree& tree, usize record, u32 at) {
        const auto& data = tree.records[record].data;
        for (u32 i = 0; i < 8 && at + 8 * i + 8 <= data.size(); ++i) {
            const u8* p = data.data() + at + 8 * i;
            slots.push_back(
                ExtentSlot{const_cast<BTree*>(&tree), record, at + 8 * i, be32(p), be32(p + 4), file_block});
            file_block += be32(p + 4);
        }
    };
    add_record_slots(catalog_, ref->second.record, ref->second.at + 16);
    if (const auto more = overflow_records_.find({cnid, fork}); more != overflow_records_.end()) {
        for (const auto& [start, record] : more->second) {
            if (record < extents_.records.size()) {
                add_record_slots(extents_, record, 0);
            }
        }
    }
    return slots;
}

/// A record whose first extent starts at or after the cut goes; the extents of other records are cut or cleared.
void HfsPlusChecker::truncate_fork(u32 cnid, u8 fork, u64 keep, u64 size) {
    const auto ref = fork_refs_.find({cnid, fork});
    if (ref == fork_refs_.end()) {
        return;
    }
    const std::vector<ExtentSlot> slots = extent_slots(cnid, fork);
    for (usize i = 0; i < slots.size(); ++i) {
        const ExtentSlot& s = slots[i];
        const bool first_of_overflow = s.tree == &extents_ && s.at == 0;
        if (first_of_overflow && s.file_block >= keep) {
            drop_record(extents_, s.record);
            while (i + 1 < slots.size() && slots[i + 1].record == s.record && slots[i + 1].tree == s.tree) {
                ++i;
            }
            continue;
        }
        if (s.file_block >= keep && (s.start != 0 || s.count != 0)) {
            edit_record32(*s.tree, s.record, s.at, 0);
            edit_record32(*s.tree, s.record, s.at + 4, 0);
        } else if (s.file_block < keep && s.file_block + s.count > keep) {
            edit_record32(*s.tree, s.record, s.at + 4, static_cast<u32>(keep - s.file_block));
        }
        moved_.insert({(s.tree == &extents_ ? u64{1} << 63U : 0U) | s.record, s.at});
    }
    std::array<u8, 8> bytes{};
    put_be64(bytes.data(), size);
    edit_record(catalog_, ref->second.record, ref->second.at, bytes);
    edit_record32(catalog_, ref->second.record, ref->second.at + 12, static_cast<u32>(keep));
}

/// fsck_hfs cuts a fork at its first extent that is not valid, and makes the block count and the size fit the
/// extents. The special files are not changed.
void HfsPlusChecker::repair_fork(const ForkState& state) {
    if (!may_fix()) {
        return;
    }
    if (state.cnid < kFirstUserId) {
        // A special file keeps its blocks; only the start block of an empty extent after its extents goes.
        const std::map<u32, usize> header_forks{{3, 192}, {4, 272}, {6, 112}, {7, 432}, {8, 352}};
        const auto at = header_forks.find(state.cnid);
        if (!state.gap || state.valid != state.counted || at == header_forks.end()) {
            return;
        }
        for (usize i = 0; i < 8; ++i) {
            u8* slot = vh_.data() + at->second + 16 + 8 * i;
            if (be32(slot + 4) == 0 && be32(slot) != 0) {
                put_be32(slot, 0);
            }
        }
        fix("fork-extents", "Cleared the start block of the empty extents of " + fork_text(state.cnid, state.fork),
            kHeaderOffset);
        return;
    }
    if (!fork_refs_.contains({state.cnid, state.fork})) {
        return;
    }
    const ForkRef ref = fork_refs_.at({state.cnid, state.fork});
    const std::string what = fork_text(state.cnid, state.fork);
    if (state.valid < state.counted || state.gap) {
        const u64 size = std::min(state.size, state.valid * block_size_);
        bool outside = false;
        for (const auto& s : extent_slots(state.cnid, state.fork)) {
            outside = outside || u64{s.start} + s.count > blocks_;
        }
        truncate_fork(state.cnid, state.fork, state.valid, size);
        fix(outside ? "block-invalid" : "fork-extents",
            "Cut " + what + " to its first " + std::to_string(state.valid) + " allocation blocks (" +
                std::to_string(size) + " bytes): its extents after them are not valid",
            0);
        return;
    }
    if (state.counted != state.blocks) {
        edit_record32(catalog_, ref.record, ref.at + 12, static_cast<u32>(state.counted));
        std::string text = "Set the allocation blocks of " + what + " to " + std::to_string(state.counted) +
                           ", which its extents hold";
        if (state.size > state.counted * block_size_) {
            std::array<u8, 8> bytes{};
            put_be64(bytes.data(), state.counted * block_size_);
            edit_record(catalog_, ref.record, ref.at, bytes);
            text += ", and its size to " + std::to_string(state.counted * block_size_) + " bytes";
        }
        fix("fork-extents", text, 0);
        return;
    }
    if (state.size > u64{state.blocks} * block_size_) {
        std::array<u8, 8> bytes{};
        put_be64(bytes.data(), u64{state.blocks} * block_size_);
        edit_record(catalog_, ref.record, ref.at, bytes);
        fix("fork-size",
            "Set the size of " + what + " to " + std::to_string(u64{state.blocks} * block_size_) +
                " bytes, which its blocks hold",
            0);
    }
}

/// The counts change the folder record in place; the thread records and the moves change the records of the catalog,
/// which the rebuild writes at the end of the pass.
void HfsPlusChecker::repair_item(u32 cnid, ItemFix fix_kind, u32 value) {
    const auto it = items_.find(cnid);
    switch (fix_kind) {
        case ItemFix::valence:
        case ItemFix::folder_count: {
            if (it == items_.end() || it->second.record == kNoRecord || reconnected_.contains(cnid)) {
                return;
            }
            const bool valence = fix_kind == ItemFix::valence;
            edit_record32(catalog_, it->second.record, valence ? 4 : 84, value);
            fix(valence ? "folder-valence" : "folder-count",
                "Set the " + std::string(valence ? "item" : "folder") + " count of the folder " + describe(cnid) +
                    " to " + std::to_string(value),
                it->second.offset);
            return;
        }
        case ItemFix::thread_missing:
        case ItemFix::thread_invalid: {
            if (it == items_.end() || reconnected_.contains(cnid)) {
                return;
            }
            const bool missing = fix_kind == ItemFix::thread_missing;
            put_thread(cnid, it->second.folder, it->second.parent, it->second.name);
            fix(missing ? "thread-missing" : "thread-invalid",
                std::string(missing ? "Added" : "Wrote again") + " the thread record of " + describe(cnid),
                it->second.offset);
            return;
        }
        case ItemFix::thread_orphan: {
            const auto thread = threads_.find(cnid);
            if (thread == threads_.end() || thread->second.record == kNoRecord) {
                return;
            }
            drop_record(catalog_, thread->second.record);
            fix("thread-orphan",
                "Removed the thread record of ID " + std::to_string(cnid) + ", which has no file or folder record",
                thread->second.offset);
            return;
        }
        case ItemFix::reconnect: reconnect(cnid); return;
    }
}

/// The free block count waits for the bitmap: write_header() sets it.
void HfsPlusChecker::repair_counts(u64 files, u64 folders, u32 next_id) {
    /// Sets a field of the volume header and adds the action when it changes.
    const auto set = [&](usize at, u64 value, const char* code, const char* what) {
        if (be32(vh_.data() + at) == static_cast<u32>(value)) {
            return;
        }
        put_be32(vh_.data() + at, static_cast<u32>(value));
        fix(code, std::string("Set the ") + what + " of the volume header to " + std::to_string(value), kHeaderOffset);
    };
    set(32, files, "volume-file-count", "file count");
    set(36, folders, "volume-folder-count", "folder count");
    if (next_id > be32(vh_.data() + 64)) {
        set(64, next_id, "next-catalog-id", "next catalog node ID");
    }
}

/// The second owner is the one to move, unless it is a special file; a range of the file system itself stays where
/// it is. The whole extent that holds the range moves to new blocks; with no room, the fork is cut at the extent.
void HfsPlusChecker::on_shared(u64 first_owner, u64 second_owner, u64 first, u64 count) {
    if (!may_fix()) {
        return;
    }
    /// Tells if an owner is a file whose extents the repair can change.
    const auto movable = [&](u64 owner) {
        return owner != ~u64{0} && owner >= kFirstUserId && owner <= ~u32{0} &&
               (fork_refs_.contains({static_cast<u32>(owner), kDataFork}) ||
                fork_refs_.contains({static_cast<u32>(owner), kResourceFork}));
    };
    const u64 victim = movable(second_owner) ? second_owner : (movable(first_owner) ? first_owner : ~u64{0});
    if (victim == ~u64{0}) {
        return;
    }
    const u64 other = victim == second_owner ? first_owner : second_owner;
    const char* code = other == ~u64{0} ? "reserved-in-use" : "cross-link";
    const std::string with = other == ~u64{0} ? "the file system" : (other == victim ? "it" : describe(other));
    const auto cnid = static_cast<u32>(victim);
    // The extents of the file that hold the range, in the order of the forks. A file that uses the range two times
    // keeps its first extent there and moves the other.
    std::vector<std::pair<u8, ExtentSlot>> holders;
    for (const u8 fork : {kDataFork, kResourceFork}) {
        for (const ExtentSlot& s : extent_slots(cnid, fork)) {
            if (s.count != 0 && u64{s.start} + s.count > first && s.start < first + count &&
                u64{s.start} + s.count <= blocks_) {
                holders.emplace_back(fork, s);
            }
        }
    }
    if (other == victim && !holders.empty()) {
        holders.erase(holders.begin());
    }
    for (const auto& [fork, s] : holders) {
        {
            const std::pair<u64, u32> key{(s.tree == &extents_ ? u64{1} << 63U : 0U) | s.record, s.at};
            if (moved_.contains(key)) {
                return;
            }
            moved_.insert(key);
            const std::string what = fork_text(cnid, fork);
            if (const auto to = allocate(s.count); to && copy_blocks(s.start, *to, s.count)) {
                edit_record32(*s.tree, s.record, s.at, *to);
                fix(code,
                    "Copied the " + std::to_string(s.count) + " blocks from block " + std::to_string(s.start) + " of " +
                        what + ", which " + with + " also uses, to block " + std::to_string(*to),
                    block_offset(s.start));
                return;
            }
            const auto ref = fork_refs_.at({cnid, fork});
            const auto& data = catalog_.records[ref.record].data;
            const u64 size = std::min<u64>(be64(data.data() + ref.at), s.file_block * block_size_);
            truncate_fork(cnid, fork, s.file_block, size);
            fix(code,
                "Cut " + what + " to its first " + std::to_string(s.file_block) + " blocks: the volume has no room " +
                    "for a copy of its blocks that " + with + " also uses",
                block_offset(s.start));
            return;
        }
    }
}

/// Uses the IDs after the largest one of the catalog and the next free ID of the volume header.
u32 HfsPlusChecker::new_id() {
    if (next_id_ == 0) {
        next_id_ = std::max<u32>(be32(vh_.data() + 64), kFirstUserId);
        for (const auto& [cnid, item] : items_) {
            next_id_ = std::max(next_id_, cnid + 1);
        }
    }
    return next_id_++;
}

/// fsck_hfs moves the files and folders that the root does not reach to a folder "lost+found" in the root.
u32 HfsPlusChecker::lost_found() {
    if (lost_found_ != 0) {
        return lost_found_;
    }
    const std::string name = utf16be("lost+found");
    for (const auto& [cnid, item] : items_) {
        if (item.folder && item.parent == kRootFolder && item.name == name) {
            lost_found_ = cnid;
        }
    }
    if (lost_found_ == 0) {
        const auto root = items_.find(kRootFolder);
        if (root == items_.end()) {
            return 0;
        }
        lost_found_ = new_id();
        std::vector<u8> data(kFolderBytes, 0);
        const u32 now = mac_now();
        put_be16(data.data(), kFolderRecord);
        put_be16(data.data() + 2, root->second.has_folder_count ? kHasFolderCount : u16{0});
        put_be32(data.data() + 8, lost_found_);
        for (const usize at : {12U, 16U, 20U, 24U}) {
            put_be32(data.data() + at, now);
        }
        put_be16(data.data() + 42, kLostFoundMode);
        add_record(catalog_, catalog_key(kRootFolder, name), std::move(data));
        put_thread(lost_found_, true, kRootFolder, name);
        fix("parent-missing", "Made the folder /lost+found (ID " + std::to_string(lost_found_) + ")", 0);
    }
    for (const auto& [cnid, item] : items_) {
        if (item.parent == lost_found_) {
            lost_found_names_.insert(item.name);
        }
    }
    return lost_found_;
}

/// The record goes under a new key with the same data; a name that lost+found has gets the ID as its name.
void HfsPlusChecker::reconnect(u32 cnid) {
    const auto it = items_.find(cnid);
    if (it == items_.end() || it->second.record == kNoRecord || reconnected_.contains(cnid) ||
        catalog_.records[it->second.record].dropped) {
        return;
    }
    const u32 parent = lost_found();
    if (parent == 0 || parent == cnid) {
        return;
    }
    const CatalogItem& item = it->second;
    const auto old_parent = items_.find(item.parent);
    const bool loop = old_parent != items_.end() && old_parent->second.folder;
    std::string name = item.name;
    if (lost_found_names_.contains(name)) {
        name = utf16be("#" + std::to_string(cnid));
    }
    lost_found_names_.insert(name);
    reconnected_.insert(cnid);
    rescan_ = true;
    std::vector<u8> data = catalog_.records[item.record].data;
    drop_record(catalog_, item.record);
    add_record(catalog_, catalog_key(parent, name), std::move(data));
    put_thread(cnid, item.folder, parent, name);
    fix(loop ? "unreachable" : "parent-missing",
        "Moved " + std::string(item.folder ? "the folder " : "the file ") + name_text(item.name) + " (ID " +
            std::to_string(cnid) + ") to /lost+found as " + name_text(name),
        item.offset);
}

/// The thread key is the ID with an empty name; the data gives the parent and the name of the item.
void HfsPlusChecker::put_thread(u32 cnid, bool folder, u32 parent, const std::string& name) {
    if (const auto old = threads_.find(cnid); old != threads_.end() && old->second.record != kNoRecord) {
        drop_record(catalog_, old->second.record);
    }
    std::vector<u8> key = catalog_key(cnid, {});
    std::erase_if(catalog_.added, [&](const LeafRecord& r) { return r.key == key; });
    std::vector<u8> data(10 + name.size(), 0);
    put_be16(data.data(), folder ? kFolderThread : kFileThread);
    put_be32(data.data() + 4, parent);
    put_be16(data.data() + 8, static_cast<u16>(name.size() / 2));
    std::copy(name.begin(), name.end(), data.begin() + 10);
    add_record(catalog_, std::move(key), std::move(data));
}

/// The free block count comes from the repaired bitmap. fsck_hfs marks the volume as unmounted and consistent after
/// a repair, and writes the backup volume header as a copy of the main one.
void HfsPlusChecker::write_header(u64 volume_bytes) {
    if (may_fix()) {
        u64 used = 0;
        for (usize i = 0; i < bitmap_fixed_.size(); ++i) {
            u8 byte = bitmap_fixed_[i];
            if ((i + 1) * 8 > blocks_) {
                byte &= static_cast<u8>(0xFF00U >> (blocks_ - i * 8));
            }
            used += static_cast<u64>(std::popcount(byte));
        }
        if (!bitmap_fixed_.empty() && blocks_ - used != be32(vh_.data() + 48)) {
            put_be32(vh_.data() + 48, static_cast<u32>(blocks_ - used));
            fix("volume-free-count",
                "Set the free block count of the volume header to " + std::to_string(blocks_ - used), kHeaderOffset);
        }
        if (next_id_ > be32(vh_.data() + 64)) {
            put_be32(vh_.data() + 64, next_id_);
        }
        const u32 attributes = be32(vh_.data() + 4);
        if ((attributes & kUnmounted) == 0) {
            put_be32(vh_.data() + 4, be32(vh_.data() + 4) | kUnmounted);
            fix("volume-dirty", "Marked the volume as unmounted correctly", kHeaderOffset);
        }
        if ((attributes & kInconsistent) != 0) {
            put_be32(vh_.data() + 4, be32(vh_.data() + 4) & ~kInconsistent);
            fix("volume-errors", "Cleared the mark of errors of the volume", kHeaderOffset);
        }
    }
    const bool changed = vh_ != vh_read_;
    const bool backup = backup_differs_ && may_fix();
    if (!changed && !backup) {
        return;
    }
    (void)patch(kHeaderOffset, vh_);
    if (volume_bytes >= 2048 && volume_bytes <= source_bytes()) {
        (void)patch(volume_bytes - 1024, vh_);
    }
    if (backup) {
        fix("backup-header-differs", "Wrote the volume header to the backup volume header", volume_bytes - 1024);
    }
}

}  // namespace dc::fs::detail
