// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// The B+ tree indexes of the NTFS checker: one walker for the $I30 folder indexes and the view indexes ($SII and
// $SDH of $Secure, $R of $Reparse, $O of $ObjId, $O and $Q of $Quota), from public documentation of the NTFS 3.1
// on-disk format: the $INDEX_ROOT, the INDX blocks of $INDEX_ALLOCATION with their update sequence arrays, the index
// entries and the $BITMAP of the blocks.

#include "le_bytes.hpp"
#include "ntfs_blocks.hpp"
#include "ntfs_checker.hpp"
#include "report_text.hpp"

#include <algorithm>
#include <bit>
#include <cstring>
#include <set>

namespace dc::fs::detail {

using namespace ntfs_check;

namespace {

/// Compares two values: -1, 0 or 1.
template <typename T>
int compare(T a, T b) noexcept {
    return a < b ? -1 : (a > b ? 1 : 0);
}

/// Compares bytes, then the lengths.
int compare_bytes(std::span<const u8> a, std::span<const u8> b) noexcept {
    const int c = std::memcmp(a.data(), b.data(), std::min(a.size(), b.size()));
    return c != 0 ? (c < 0 ? -1 : 1) : compare(a.size(), b.size());
}

}  // namespace

/// Puts each folder with an $I30 index through check_folder_index().
void NtfsChecker::check_indexes() {
    for (u64 n = 0; n < record_count_; ++n) {
        if (live_base(n) && records_[static_cast<usize>(n)].has_index) {
            folders_.push_back(n);
        }
    }
    for (usize i = 0; i < folders_.size(); ++i) {
        if (stopped()) {
            return;
        }
        check_folder_index(folders_[i]);
        progress(0.6 + 0.3 * static_cast<f64>(i + 1) / static_cast<f64>(folders_.size()));
    }
}

/// Walks the $I30 index; each entry must name a base record in use whose $FILE_NAME in this folder has the same name
/// and name space. The entries mark the names that an index holds and give the children of the folder.
void NtfsChecker::check_folder_index(u64 folder) {
    const bool keep_names = folder == kRecordRoot || folder == kRecordExtend;
    auto& children = children_[folder];
    walk_index(folder, u"$I30", [&](const NtfsIndexEntry& e) {
        const auto& key = e.key;
        if (key.size() < 0x42 || key[0x40] == 0 || 0x42 + 2 * static_cast<usize>(key[0x40]) > key.size()) {
            add_index(folder, u"$I30", FindingLevel::problem, "index-key",
                      describe(folder) + " has an index key that is not valid", e.offset);
            return;
        }
        const std::u16string name = ntfs_units_of(key.data() + 0x42, key[0x40]);
        const u8 space = key[0x41];
        const u64 ref = le64(e.entry);
        const u64 target = ref & kRecordMask;
        const auto sequence = static_cast<u16>(ref >> 48U);
        if ((le64(key.data()) & kRecordMask) != folder) {
            add_index(folder, u"$I30", FindingLevel::problem, "index-key-parent",
                      describe(folder) + " has the entry \"" + ntfs_text_of(name) + "\" whose key names another parent",
                      e.offset);
        }
        if (space != kNamespaceDos) {
            ++report_.stats.index_entries;
        }
        if (sequence == 0 && target >= kSystemRecords) {
            add_index(folder, u"$I30", FindingLevel::warning, "index-sequence-zero",
                      describe(folder) + " has the entry \"" + ntfs_text_of(name) + "\" with the sequence number 0",
                      e.offset);
        }
        if (!live_base(target) || (sequence != 0 && records_[static_cast<usize>(target)].sequence != sequence)) {
            add_index(folder, u"$I30", FindingLevel::problem, "index-entry-dangling",
                      describe(folder) + " has the entry \"" + ntfs_text_of(name) + "\" for MFT record " +
                          std::to_string(target) + ", which is not in use or was used again for another file",
                      e.offset);
            if (repairing() && space != kNamespaceDos && (le32(key.data() + 0x38) & kFileDirectory) != 0) {
                lost_entries_.emplace(ref, std::pair(folder, name));
            }
            return;
        }
        auto& t = records_[static_cast<usize>(target)];
        const auto it = std::find_if(t.names.begin(), t.names.end(), [&](const NtfsNameInfo& ni) {
            return (ni.parent & kRecordMask) == folder && ni.name == name && ni.space == space;
        });
        if (it == t.names.end()) {
            restore_name(folder, target, key, sequence);
            add_index(folder, u"$I30", FindingLevel::problem, "index-entry-stale",
                      describe(folder) + " has the entry \"" + ntfs_text_of(name) + "\" for MFT record " +
                          std::to_string(target) + ", but that record has no such name in this folder",
                      e.offset);
            return;
        }
        it->indexed = true;
        const u32 key_flags = le32(key.data() + 0x38);
        if (((key_flags & kFileDirectory) != 0) != t.has_index && target != folder) {
            add_index(folder, u"$I30", FindingLevel::warning, "index-directory-flag",
                      describe(folder) + " has the entry \"" + ntfs_text_of(name) +
                          "\" whose directory flag does not agree with the record",
                      e.offset);
        }
        if (!t.has_index && t.has_data && t.names.size() == 1 && target >= kFirstUserRecord &&
            le64(key.data() + 0x30) != t.data_size) {
            add(FindingLevel::info, "index-size-stale",
                describe(folder) + " has the entry \"" + ntfs_text_of(name) + "\" with an old size (" +
                    std::to_string(le64(key.data() + 0x30)) + " bytes; the file has " + std::to_string(t.data_size) +
                    ")",
                e.offset);
        }
        if (space != kNamespaceDos && target != folder) {
            children.push_back(target);
            if (keep_names) {
                named_children_[folder].emplace_back(name, target);
            }
        }
    });
}

/// Reads the root, then each sub-node in the order of the keys. Each INDX block is read once; a second entry that
/// points to it is a loop. The keys must come in the order of the collation rule of the root.
bool NtfsChecker::walk_index(u64 record, std::u16string_view name,
                             const std::function<void(const NtfsIndexEntry&)>& entry) {
    const u64 at_record = record_offset(record);
    const std::string what = describe(record) + " (index " + ntfs_text_of(name) + ")";
    const auto root = kept(record, kAttrIndexRoot, name);
    if (!root || !root->resident || root->value.size() < 32) {
        add_index(record, name, FindingLevel::problem, "index-root", what + " has no valid index root", at_record);
        return false;
    }
    const auto& rv = root->value;
    const u32 indexed = le32(rv.data());
    const u32 rule = le32(rv.data() + 4);
    const u64 block_bytes = le32(rv.data() + 8);
    if (name == u"$I30" ? (indexed != kAttrFileName || rule != kCollateFileName) : indexed != 0) {
        add_index(record, name, FindingLevel::problem, "index-root",
                  what +
                      " has an index root with an indexed type or a collation rule "
                      "that is not valid",
                  at_record);
        return false;
    }
    if (rule != kCollateBinary && rule != kCollateFileName && rule != kCollateUlong && rule != kCollateSid &&
        rule != kCollateSecurityHash && rule != kCollateUlongs) {
        add_index(record, name, FindingLevel::problem, "index-root",
                  what + " has the collation rule " + hex(rule, 2) + "h, which is not known", at_record);
        return false;
    }
    if (block_bytes != index_bytes_) {
        add_index(record, name, FindingLevel::warning, "index-block-size",
                  what + " has index blocks of " + std::to_string(block_bytes) + " bytes; the boot sector gives " +
                      std::to_string(index_bytes_),
                  at_record);
    } else if (rv[12] != (block_bytes >= cluster_bytes_ ? block_bytes / cluster_bytes_ : block_bytes / kNtfsStride)) {
        add_index(record, name, FindingLevel::warning, "index-block-size",
                  what + " has an index root with " + std::to_string(rv[12]) +
                      " clusters for each index block, which does not agree with the size of the block",
                  at_record);
    }
    auto allocation = kept(record, kAttrIndexAllocation, name);
    if (allocation && allocation->resident) {
        add_index(record, name, FindingLevel::problem, "index-allocation-resident",
                  what + " has a resident $INDEX_ALLOCATION", at_record);
        allocation.reset();
    }
    const auto bits = kept(record, kAttrBitmap, name);
    NtfsStream blocks;
    if (allocation) {
        blocks.size = allocation->size;
        blocks.initialized = allocation->initialized;
        blocks.runs = allocation->runs;
    }
    const bool can_have_blocks = allocation && std::has_single_bit(block_bytes) && block_bytes >= kNtfsStride;
    const u64 vcn_bytes = block_bytes >= cluster_bytes_ ? cluster_bytes_ : kNtfsStride;
    const u64 block_count = can_have_blocks ? blocks.size / block_bytes : 0;
    std::vector<u8> bitmap;
    if (allocation) {
        if (!bits) {
            add_index(record, name, FindingLevel::problem, "index-bitmap-missing",
                      what + " has index blocks, but no $BITMAP", at_record);
        } else if (auto v = value_of(*bits, block_count / 8 + 8); v.ok()) {
            bitmap = std::move(v).value();
            if (bitmap.size() * 8 < block_count) {
                add_index(record, name, FindingLevel::problem, "index-bitmap-size",
                          what + " has a $BITMAP with fewer bits than it has index blocks", at_record);
            }
        }
    }

    std::set<u64> visited;
    std::set<int> leaf_depths;
    std::vector<u8> previous;
    bool have_previous = false;
    std::vector<u8> block(can_have_blocks ? static_cast<usize>(block_bytes) : 0);
    u64 unit = ~u64{0};
    std::vector<u8> cache;
    bool broken = false;
    const bool view = name != u"$I30";

    /// Checks the entries of a node, and the sub-nodes before the entries that point to them.
    std::function<void(std::vector<u8>, bool, int, u64)> node = [&](std::vector<u8> entries, bool large, int depth,
                                                                    u64 offset) {
        bool has_children = false;
        for (usize at = 0; !broken;) {
            if (at + 16 > entries.size()) {
                add_index(record, name, FindingLevel::problem, "index-node",
                          what + " has an index node without a last entry", offset);
                broken = true;
                return;
            }
            const u8* e = entries.data() + at;
            const usize length = le16(e + 8);
            const usize key_length = le16(e + 10);
            const u16 flags = le16(e + 12);
            if (length < 16 || length > entries.size() - at || 16 + key_length > length || (length & 7U) != 0) {
                add_index(record, name, FindingLevel::problem, "index-node",
                          what + " has an index entry with a length that is not valid", offset);
                broken = true;
                return;
            }
            if ((flags & 0x0002U) != 0 && key_length != 0) {
                add_index(record, name, FindingLevel::warning, "index-end-entry", what + " has a last entry with a key",
                          offset);
            }
            if ((flags & 0x0001U) != 0) {
                has_children = true;
                const u64 vcn = length >= 24 ? le64(e + length - 8) : 0;
                if (length < 24 || !can_have_blocks || depth + 1 >= kMaxIndexDepth || vcn * vcn_bytes >= blocks.size ||
                    (vcn * vcn_bytes) % block_bytes != 0) {
                    add_index(record, name, FindingLevel::problem, "index-subnode",
                              what + " has an index entry with a sub-node (VCN " + std::to_string(vcn) +
                                  ") that is not valid",
                              offset);
                    broken = true;
                    return;
                }
                const u64 index = vcn * vcn_bytes / block_bytes;
                if (!visited.insert(index).second) {
                    add_index(
                        record, name, FindingLevel::problem, "index-loop",
                        what + " has two index entries that point to the same block (VCN " + std::to_string(vcn) + ")",
                        offset);
                    broken = true;
                    return;
                }
                auto n = read_ntfs_stream(source(), static_cast<u32>(cluster_bytes_), blocks, vcn * vcn_bytes, block,
                                          unit, cache);
                const u64 block_offset = [&] {
                    for (const auto& run : blocks.runs) {
                        const u64 b = vcn * vcn_bytes;
                        if (!run.sparse && b >= run.vcn * cluster_bytes_ &&
                            b < (run.vcn + run.length) * cluster_bytes_) {
                            return run.lcn * cluster_bytes_ + b - run.vcn * cluster_bytes_;
                        }
                    }
                    return offset;
                }();
                if (!n.ok() || n.value() != block.size()) {
                    add_index(record, name, FindingLevel::problem, "index-block-read",
                              what + " has an index block (VCN " + std::to_string(vcn) + ") that cannot be read",
                              block_offset);
                    broken = true;
                    return;
                }
                const bool signature = std::memcmp(block.data(), "INDX", 4) == 0;
                if (!signature || !apply_ntfs_fixups(block, "INDX").ok()) {
                    add_index(record, name, FindingLevel::problem,
                              signature ? "index-block-torn" : "index-block-signature",
                              what + " has an index block (VCN " + std::to_string(vcn) + ") that " +
                                  (signature ? "was not written in full" : "has no INDX signature"),
                              block_offset);
                    broken = true;
                    return;
                }
                if (le64(block.data() + 0x10) != vcn) {
                    add_index(record, name, FindingLevel::problem, "index-block-vcn",
                              what + " has an index block that gives VCN " + std::to_string(le64(block.data() + 0x10)) +
                                  " at VCN " + std::to_string(vcn),
                              block_offset);
                }
                const usize first = 0x18 + static_cast<usize>(le32(block.data() + 0x18));
                const usize end = 0x18 + static_cast<usize>(le32(block.data() + 0x1C));
                if (first > end || end > block.size() || first < 0x28) {
                    add_index(
                        record, name, FindingLevel::problem, "index-node",
                        what + " has an index block (VCN " + std::to_string(vcn) + ") with a node that is not valid",
                        block_offset);
                    broken = true;
                    return;
                }
                if (0x18 + u64{le32(block.data() + 0x20)} != block.size()) {
                    add_index(record, name, FindingLevel::problem, "index-node-size",
                              what + " has an index block (VCN " + std::to_string(vcn) +
                                  ") that does not give the size of the block as its allocated size",
                              block_offset);
                }
                node(std::vector<u8>(block.begin() + static_cast<std::ptrdiff_t>(first),
                                     block.begin() + static_cast<std::ptrdiff_t>(end)),
                     (block[0x24] & 0x01U) != 0, depth + 1, block_offset);
                if (broken) {
                    return;
                }
            }
            if ((flags & 0x0002U) != 0) {
                break;
            }
            const std::span<const u8> key(e + 16, key_length);
            if (have_previous && collate_keys(rule, previous, key) > 0) {
                add_index(record, name, FindingLevel::problem, "index-order",
                          what + " has index entries that are not in order", offset);
            }
            if (have_previous && !view && key.size() >= 0x42 && previous.size() == key.size() &&
                previous[0x40] == key[0x40] && std::equal(key.begin() + 0x42, key.end(), previous.begin() + 0x42)) {
                add_index(record, name, FindingLevel::problem, "index-duplicate-name",
                          what + " has two entries with the same name", offset);
            }
            previous.assign(key.begin(), key.end());
            have_previous = true;
            NtfsIndexEntry item;
            item.entry = e;
            item.length = length;
            item.key = key;
            item.offset = offset;
            if (view) {
                const usize data_offset = le16(e);
                const usize data_length = le16(e + 2);
                if (data_offset > length || data_length > length - data_offset) {
                    add_index(record, name, FindingLevel::problem, "index-node",
                              what + " has an index entry with data outside it", offset);
                    at += length;
                    continue;
                }
                item.data = std::span<const u8>(e + data_offset, data_length);
            }
            entry(item);
            at += length;
        }
        if (!has_children) {
            leaf_depths.insert(depth);
        }
        if (has_children != large) {
            add_index(record, name, FindingLevel::warning, "index-node-flag",
                      what + " has an index node whose flag does not agree with its sub-nodes", offset);
        }
    };

    const usize first = 16 + static_cast<usize>(le32(rv.data() + 16));
    const usize end = 16 + static_cast<usize>(le32(rv.data() + 20));
    if (first > end || end > rv.size() || first < 32) {
        add_index(record, name, FindingLevel::problem, "index-root",
                  what + " has an index root with a node that is not valid", at_record);
        return false;
    }
    if (const u64 allocated = 16 + u64{le32(rv.data() + 24)}; allocated < end || allocated > rv.size()) {
        add_index(record, name, FindingLevel::problem, "index-node-size",
                  what + " has an index root whose allocated size is not between its entries and its value", at_record);
    }
    node(
        std::vector<u8>(rv.begin() + static_cast<std::ptrdiff_t>(first), rv.begin() + static_cast<std::ptrdiff_t>(end)),
        (rv[28] & 0x01U) != 0, 0, at_record);
    if (broken) {
        return false;
    }
    if (leaf_depths.size() > 1) {
        add_index(record, name, FindingLevel::problem, "index-depth",
                  what + " has leaves that are not all at the same depth", at_record);
    }
    if (allocation && bits) {
        for (const u64 b : visited) {
            if (b / 8 >= bitmap.size() || ((bitmap[static_cast<usize>(b / 8)] >> (b % 8)) & 1U) == 0) {
                add_index(record, name, FindingLevel::problem, "index-bitmap-free-in-use",
                          what + " uses index block " + std::to_string(b) + ", but its $BITMAP gives it as free",
                          at_record);
            }
        }
        // A bit after the last block is wrong too: a program would read a block that is not there.
        for_each_bit_run(bitmap, 0, bitmap.size() * 8, true, [&](u64 start, u64 count) {
            for (u64 b = start; b < start + count; ++b) {
                if (visited.count(b) == 0) {
                    add_index(record, name, FindingLevel::warning, "index-bitmap-lost",
                              what + " has index block " + std::to_string(b) +
                                  " marked as used in its $BITMAP, but no index node uses it",
                              at_record);
                }
            }
        });
    }
    return true;
}

/// File names compare through $UpCase; the numbers compare as little-endian 32-bit values; a SID and binary keys
/// compare byte by byte.
int NtfsChecker::collate_keys(u32 rule, std::span<const u8> a, std::span<const u8> b) const noexcept {
    switch (rule) {
        case kCollateFileName: {
            if (a.size() < 0x42 || b.size() < 0x42 || 0x42 + 2 * static_cast<usize>(a[0x40]) > a.size() ||
                0x42 + 2 * static_cast<usize>(b[0x40]) > b.size()) {
                return 0;
            }
            return collate(ntfs_units_of(a.data() + 0x42, a[0x40]), ntfs_units_of(b.data() + 0x42, b[0x40]));
        }
        case kCollateUlong:
            if (a.size() < 4 || b.size() < 4) {
                return 0;
            }
            return compare(le32(a.data()), le32(b.data()));
        case kCollateSecurityHash:
            if (a.size() < 8 || b.size() < 8) {
                return 0;
            }
            if (const int c = compare(le32(a.data()), le32(b.data())); c != 0) {
                return c;
            }
            return compare(le32(a.data() + 4), le32(b.data() + 4));
        case kCollateUlongs: {
            const usize n = std::min(a.size(), b.size()) / 4;
            for (usize i = 0; i < n; ++i) {
                if (const int c = compare(le32(a.data() + 4 * i), le32(b.data() + 4 * i)); c != 0) {
                    return c;
                }
            }
            return compare(a.size(), b.size());
        }
        default: return compare_bytes(a, b);
    }
}

}  // namespace dc::fs::detail
