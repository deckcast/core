// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

/// @file
/// The repair services of the HFS and HFS+ checkers: the edits of leaf records, the rebuild of a B-tree from its leaf
/// records, the repaired volume bitmap, and the allocation and copy of blocks. The changes follow fsck_hfs, which also
/// writes a B-tree again when its nodes have damage. The HFS+ repairs that use them are in hfsplus_repair.cpp.

#include "hfs_checker.hpp"

#include "le_bytes.hpp"

#include <algorithm>
#include <cstring>

namespace dc::fs::detail {

namespace {

using namespace btree;
/// The blocks that one copy step reads and writes.
constexpr u32 kCopyStep = 256;

/// Sets or clears bit i of a bitmap with the high bit first.
void put_msb_bit(std::span<u8> bitmap, u64 i, bool value) noexcept {
    if (i / 8 >= bitmap.size()) {
        return;
    }
    const auto mask = static_cast<u8>(0x80U >> (i % 8U));
    u8& byte = bitmap[static_cast<usize>(i / 8)];
    byte = value ? static_cast<u8>(byte | mask) : static_cast<u8>(byte & ~mask);
}

/// Rounds up to an even number.
constexpr usize even(usize n) noexcept {
    return (n + 1) & ~usize{1};
}

/// One record of a node that the rebuild writes: the key (with its length) and the data.
struct NodeRecord {
    std::vector<u8> key;   ///< The key.
    std::vector<u8> data;  ///< The data.
};

}  // namespace

/// The base does not repair forks.
void HfsTreeChecker::repair_fork(const ForkState& /*state*/) {}

/// The base does not repair items.
void HfsTreeChecker::repair_item(u32 /*cnid*/, ItemFix /*fix*/, u32 /*value*/) {}

/// The base does not repair the counts.
void HfsTreeChecker::repair_counts(u64 /*files*/, u64 /*folders*/, u32 /*next_id*/) {}

/// Sets the flags of the tree and of the pass.
void HfsTreeChecker::damage(BTree& tree, const char* code) noexcept {
    if (!repairing()) {
        return;
    }
    tree.damaged = true;
    tree_damaged_ = true;
    need_rebuild(tree, code);
}

/// Keeps the first code, for the action of the rebuild.
void HfsTreeChecker::need_rebuild(BTree& tree, const char* code) noexcept {
    if (!repairing()) {
        return;
    }
    tree.rebuild = true;
    if (tree.cause == nullptr) {
        tree.cause = code;
    }
}

/// Walks the runs of the file and patches each piece.
void HfsTreeChecker::write_tree(const BTree& tree, u64 at, std::span<const u8> bytes) {
    usize done = 0;
    u64 file_at = 0;
    for (const auto& [offset, length] : tree.places) {
        if (done == bytes.size()) {
            break;
        }
        const u64 place_end = file_at + length;
        if (at + done < place_end && at + done >= file_at) {
            const u64 in_place = at + done - file_at;
            const auto n = static_cast<usize>(std::min<u64>(length - in_place, bytes.size() - done));
            (void)patch(offset + in_place, bytes.subspan(done, n));
            done += n;
        }
        file_at = place_end;
    }
}

/// The copy, the bytes of the tree in memory and the volume change together, so that a later edit or a rebuild in
/// the same pass sees the change.
void HfsTreeChecker::edit_record(BTree& tree, usize record, usize at, std::span<const u8> bytes) {
    if (record >= tree.records.size()) {
        return;
    }
    LeafRecord& r = tree.records[record];
    if (at + bytes.size() > r.data.size()) {
        return;
    }
    std::memcpy(r.data.data() + at, bytes.data(), bytes.size());
    if (r.at + at + bytes.size() <= tree.bytes.size()) {
        std::memcpy(tree.bytes.data() + r.at + at, bytes.data(), bytes.size());
    }
    write_tree(tree, r.at + at, bytes);
}

/// Writes the value in big-endian order.
void HfsTreeChecker::edit_record32(BTree& tree, usize record, usize at, u32 value) {
    std::array<u8, 4> bytes{};
    put_be32(bytes.data(), value);
    edit_record(tree, record, at, bytes);
}

/// Writes the value in big-endian order.
void HfsTreeChecker::edit_record16(BTree& tree, usize record, usize at, u16 value) {
    std::array<u8, 2> bytes{};
    put_be16(bytes.data(), value);
    edit_record(tree, record, at, bytes);
}

/// Cuts the copy of the record. The rebuild writes the tree again with the shorter record.
void HfsTreeChecker::trim_record(BTree& tree, usize record, usize bytes, const char* code) {
    if (record >= tree.records.size() || tree.records[record].data.size() <= bytes) {
        return;
    }
    tree.records[record].data.resize(bytes);
    need_rebuild(tree, code);
}

/// Marks the record and asks for the rebuild.
void HfsTreeChecker::drop_record(BTree& tree, usize record) {
    if (record >= tree.records.size() || tree.records[record].dropped) {
        return;
    }
    tree.records[record].dropped = true;
    tree.rebuild = true;
}

/// The record goes only when the pass may change more than the trees.
void HfsTreeChecker::drop_bad_record(BTree& tree, const char* code, u64 offset) {
    if (!may_fix() || current_record_ == kNoRecord) {
        return;
    }
    drop_record(tree, current_record_);
    fix(code, std::string("Removed a record that is not valid from the ") + tree.name + " B-tree", offset);
}

/// Keeps the record for the rebuild.
void HfsTreeChecker::add_record(BTree& tree, std::vector<u8> key, std::vector<u8> data) {
    tree.added.push_back(LeafRecord{std::move(key), std::move(data), 0, false});
    tree.rebuild = true;
}

/// The live leaves are the nodes that the walk reached and the nodes of the chain of leaves from the first leaf. A
/// free node can keep the records of deleted files, so the scan does not read nodes that nothing links.
void HfsTreeChecker::scan_leaves(BTree& tree) {
    const usize ns = tree.node_size;
    std::vector<u8> take(tree.total_nodes, 0);
    for (u32 node = 1; node < tree.total_nodes && node < tree.visited.size(); ++node) {
        take[node] = tree.visited[node];
    }
    for (u32 node = tree.first_leaf, guard = 0; node != 0 && node < tree.total_nodes && guard < tree.total_nodes;
         ++guard) {
        const u8* n = tree.bytes.data() + u64{node} * ns;
        if (static_cast<s8>(n[8]) != kLeafNode) {
            break;
        }
        take[node] = 1;
        node = be32(n);
    }
    std::vector<u64> dropped;
    for (const auto& r : tree.records) {
        if (r.dropped) {
            dropped.push_back(r.at);
        }
    }
    std::vector<LeafRecord> found;
    for (u32 node = 1; node < tree.total_nodes; ++node) {
        const std::span<const u8> n(tree.bytes.data() + u64{node} * ns, ns);
        // A leaf with a damaged kind or height still gives its records.
        if (take[node] == 0 || (static_cast<s8>(n[8]) != kLeafNode && n[9] != 1)) {
            continue;
        }
        const u16 count = be16(n.data() + 10);
        if (count == 0 || kDescriptorBytes + 2 * (usize{count} + 1) > ns) {
            continue;
        }
        for (u16 i = 0; i < count; ++i) {
            std::span<const u8> key;
            std::span<const u8> data;
            if (!record_of(tree, n, count, i, false, key, data)) {
                break;
            }
            const u64 at = u64{node} * ns + static_cast<u64>(data.data() - n.data());
            found.push_back(LeafRecord{std::vector<u8>(key.begin(), key.end()),
                                       std::vector<u8>(data.begin(), data.end()), at,
                                       std::find(dropped.begin(), dropped.end(), at) != dropped.end()});
        }
    }
    tree.records = std::move(found);
    tree.unsorted = true;
}

/// A tree whose walk gave the records in order keeps that order, and each added record goes in its place. Other
/// trees are sorted. Of two records with the same key, the first one stays.
std::optional<std::vector<const HfsTreeChecker::LeafRecord*>> HfsTreeChecker::sorted_records(BTree& tree) {
    bool unknown = false;
    /// Orders two records; an unknown order falls back to the bytes and marks the result as not usable.
    const auto less = [&](const LeafRecord* a, const LeafRecord* b) {
        const int c = compare_keys(tree, a->key, b->key);
        if (c == kOrderUnknown) {
            unknown = true;
            return a->key < b->key;
        }
        return c < 0;
    };
    std::vector<const LeafRecord*> out;
    for (const auto& r : tree.records) {
        if (!r.dropped) {
            out.push_back(&r);
        }
    }
    std::vector<const LeafRecord*> added;
    for (const auto& r : tree.added) {
        added.push_back(&r);
    }
    if (tree.unsorted) {
        out.insert(out.end(), added.begin(), added.end());
        std::stable_sort(out.begin(), out.end(), less);
    } else {
        for (const LeafRecord* r : added) {
            out.insert(std::upper_bound(out.begin(), out.end(), r, less), r);
        }
    }
    if (unknown) {
        return std::nullopt;
    }
    std::vector<const LeafRecord*> unique;
    for (const LeafRecord* r : out) {
        if (unique.empty() || compare_keys(tree, unique.back()->key, r->key) != 0) {
            unique.push_back(r);
        }
    }
    return unique;
}

/// Packs the records into leaf nodes, then the first key of each node into the index nodes of the level above,
/// until one node is the root. The nodes take the numbers from 1 up, past the map nodes. The header node keeps its
/// other fields; the map gives the nodes in use. Free nodes are erased, as fsck_hfs does. Only the nodes that change
/// are written.
bool HfsTreeChecker::rebuild_tree(BTree& tree) {
    if (!tree.rebuild || !tree.loaded) {
        return false;
    }
    if (tree.damaged) {
        scan_leaves(tree);
    }
    const auto sorted = sorted_records(tree);
    if (!sorted) {
        return false;
    }
    const usize ns = tree.node_size;
    const auto total = static_cast<u32>(tree.bytes.size() / ns);
    const bool big = big_keys();
    const usize length_bytes = big ? 2 : 1;
    const bool variable = big ? (tree.attributes & kVariableIndexKeys) != 0 : false;
    std::vector<u8> in_use(total, 0);
    in_use[0] = 1;
    for (const u32 m : tree.map_nodes) {
        if (m < total) {
            in_use[m] = 1;
        }
    }
    std::vector<u8> out(tree.bytes.begin(), tree.bytes.begin() + static_cast<std::ptrdiff_t>(u64{total} * ns));
    u32 next = 1;
    /// Gives the next free node number, or 0 when the file has none.
    const auto take_node = [&]() -> u32 {
        while (next < total && in_use[next] != 0) {
            ++next;
        }
        if (next >= total) {
            return 0;
        }
        in_use[next] = 1;
        return next++;
    };
    /// Writes one level of nodes and gives the first key and the number of each node, or nothing when the records
    /// do not fit.
    const auto pack = [&](const std::vector<NodeRecord>& records, s8 kind,
                          u8 height) -> std::optional<std::vector<std::pair<std::vector<u8>, u32>>> {
        std::vector<std::pair<std::vector<u8>, u32>> nodes;
        usize i = 0;
        while (i < records.size()) {
            const u32 node = take_node();
            if (node == 0) {
                return std::nullopt;
            }
            u8* n = out.data() + u64{node} * ns;
            std::memset(n, 0, ns);
            n[8] = static_cast<u8>(kind);
            n[9] = height;
            usize used = kDescriptorBytes;
            u16 count = 0;
            nodes.emplace_back(records[i].key, node);
            while (i < records.size()) {
                const auto& r = records[i];
                const usize bytes = even(even(r.key.size()) + r.data.size());
                if (used + bytes + 2 * (usize{count} + 2) > ns) {
                    break;
                }
                std::memcpy(n + used, r.key.data(), r.key.size());
                std::memcpy(n + used + even(r.key.size()), r.data.data(), r.data.size());
                put_be16(n + ns - 2 * (usize{count} + 1), static_cast<u16>(used));
                used += bytes;
                ++count;
                ++i;
            }
            if (count == 0) {
                return std::nullopt;  // One record is larger than a node.
            }
            put_be16(n + ns - 2 * (usize{count} + 1), static_cast<u16>(used));
            put_be16(n + 10, count);
        }
        for (usize k = 0; k < nodes.size(); ++k) {
            u8* n = out.data() + u64{nodes[k].second} * ns;
            put_be32(n, k + 1 < nodes.size() ? nodes[k + 1].second : 0U);
            put_be32(n + 4, k > 0 ? nodes[k - 1].second : 0U);
        }
        return nodes;
    };

    std::vector<NodeRecord> level;
    level.reserve(sorted->size());
    for (const LeafRecord* r : *sorted) {
        level.push_back(NodeRecord{r->key, r->data});
    }
    u32 depth = 0;
    u32 root = 0;
    u32 first_leaf = 0;
    u32 last_leaf = 0;
    while (!level.empty()) {
        const auto nodes = pack(level, depth == 0 ? kLeafNode : kIndexNode, static_cast<u8>(depth + 1));
        if (!nodes) {
            return false;
        }
        ++depth;
        if (depth == 1) {
            first_leaf = nodes->front().second;
            last_leaf = nodes->back().second;
        }
        if (nodes->size() == 1) {
            root = nodes->front().second;
            break;
        }
        std::vector<NodeRecord> index;
        for (const auto& [key, node] : *nodes) {
            NodeRecord r;
            r.key = key;
            if (!variable) {
                // The index keys have the largest key length (HFS, and HFS+ trees without variable index keys).
                r.key.resize(length_bytes + tree.max_key, 0);
                if (big) {
                    put_be16(r.key.data(), tree.max_key);
                } else {
                    r.key[0] = static_cast<u8>(tree.max_key);
                }
            }
            r.data.resize(4);
            put_be32(r.data.data(), node);
            index.push_back(std::move(r));
        }
        level = std::move(index);
    }

    // The header record and the map.
    u32 used = 0;
    for (u32 node = 0; node < total; ++node) {
        if (in_use[node] == 0) {
            std::memset(out.data() + u64{node} * ns, 0, ns);
        } else {
            ++used;
        }
    }
    // The header node: its descriptor, its three records at their usual places, and the header record.
    u8* header = out.data();
    put_be32(header + 4, 0);
    header[8] = static_cast<u8>(kHeaderNode);
    header[9] = 0;
    put_be16(header + 10, 3);
    put_be16(header + ns - 2, static_cast<u16>(kDescriptorBytes));
    put_be16(header + ns - 4, static_cast<u16>(kHeaderMapAt - kUserDataBytes));
    put_be16(header + ns - 6, static_cast<u16>(kHeaderMapAt));
    put_be16(header + ns - 8, static_cast<u16>(ns - 8));
    for (auto& place : tree.map_places) {
        if (place.first < ns) {
            place = {kHeaderMapAt, ns - 8 - kHeaderMapAt};
        }
    }
    u8* h = out.data() + kDescriptorBytes;
    put_be16(h, static_cast<u16>(depth));
    put_be32(h + 2, root);
    put_be32(h + 6, static_cast<u32>(sorted->size()));
    put_be32(h + 10, first_leaf);
    put_be32(h + 14, last_leaf);
    put_be16(h + 20, tree.max_key);
    put_be32(h + 22, total);
    put_be32(h + 26, total - used);
    put_be16(h + 30, 0);
    if (h[36] != 128 && h[36] != 255) {
        h[36] = 0;
    }
    std::fill(h + 42, h + 106, u8{0});
    u64 map_bits = 0;
    for (const auto& [at, bytes] : tree.map_places) {
        map_bits += bytes * 8;
    }
    if (map_bits < total) {
        return false;
    }
    u64 bit = 0;
    for (const auto& [at, bytes] : tree.map_places) {
        const std::span<u8> map(out.data() + at, static_cast<usize>(bytes));
        std::fill(map.begin(), map.end(), u8{0});
        for (u64 i = 0; i < bytes * 8; ++i, ++bit) {
            put_msb_bit(map, i, bit < total && in_use[static_cast<usize>(bit)] != 0);
        }
    }

    for (u32 node = 0; node < total; ++node) {
        const u64 at = u64{node} * ns;
        if (std::memcmp(out.data() + at, tree.bytes.data() + at, ns) != 0) {
            write_tree(tree, at, std::span<const u8>(out.data() + at, ns));
        }
    }
    std::copy(out.begin(), out.end(), tree.bytes.begin());
    if (tree.cause != nullptr) {
        fix(tree.cause,
            std::string("Wrote the ") + tree.name + " B-tree again from its " + std::to_string(sorted->size()) +
                " leaf records",
            tree_offset(tree, 0));
    }
    return true;
}

/// Looks for the first run of free blocks in the repaired bitmap that no fork and no reserved range uses.
std::optional<u32> HfsTreeChecker::allocate(u32 count) {
    if (count == 0 || bitmap_fixed_.empty()) {
        return std::nullopt;
    }
    const auto& used = ledger_.used();
    usize u = 0;
    usize v = 0;
    u64 run = 0;
    for (u64 block = 0; block < blocks_; ++block) {
        while (u < used.size() && used[u].first + used[u].count <= block) {
            ++u;
        }
        while (v < reserved_.size() && reserved_[v].first + reserved_[v].count <= block) {
            ++v;
        }
        const bool taken = msb_bit(bitmap_fixed_, block) || (u < used.size() && used[u].first <= block) ||
                           (v < reserved_.size() && reserved_[v].first <= block);
        run = taken ? 0 : run + 1;
        if (run == count) {
            const u64 first = block + 1 - count;
            for (u64 b = first; b <= block; ++b) {
                put_msb_bit(bitmap_fixed_, b, true);
            }
            return static_cast<u32>(first);
        }
    }
    return std::nullopt;
}

/// Reads and writes kCopyStep blocks at a time.
bool HfsTreeChecker::copy_blocks(u32 from, u32 to, u32 count) {
    std::vector<u8> buffer;
    for (u32 done = 0; done < count;) {
        const u32 n = std::min(kCopyStep, count - done);
        buffer.resize(usize{n} * block_size_);
        if (!read(block_offset(u64{from} + done), buffer).ok() || !patch(block_offset(u64{to} + done), buffer).ok()) {
            return false;
        }
        done += n;
    }
    return true;
}

/// Writes, in each run of the allocation file, the bytes from the first to the last one that changed.
void HfsTreeChecker::write_bitmap() {
    usize at = 0;
    for (const auto& [offset, bytes] : bitmap_places_) {
        const usize to = std::min(bitmap_fixed_.size(), at + static_cast<usize>(bytes));
        usize lo = to;
        usize hi = at;
        for (usize i = at; i < to; ++i) {
            if (bitmap_fixed_[i] != bitmap_[i]) {
                lo = std::min(lo, i);
                hi = i + 1;
            }
        }
        if (lo < hi) {
            (void)patch(offset + (lo - at), std::span<const u8>(bitmap_fixed_).subspan(lo, hi - lo));
        }
        at = to;
    }
}

/// A pass with a damaged tree may not see all forks, so it frees nothing.
void HfsTreeChecker::on_lost(u64 first, u64 count) {
    if (!may_fix()) {
        return;
    }
    for (u64 b = first; b < first + count; ++b) {
        put_msb_bit(bitmap_fixed_, b, false);
    }
    fix("bitmap-lost",
        "Freed " + std::to_string(count) + " blocks from block " + std::to_string(first) + " that no fork uses",
        block_offset(first));
}

/// Marking a block as used never loses data, so it is safe in each pass.
void HfsTreeChecker::on_free_in_use(u64 first, u64 count) {
    for (u64 b = first; b < first + count; ++b) {
        put_msb_bit(bitmap_fixed_, b, true);
    }
    fix("bitmap-free-in-use",
        "Marked " + std::to_string(count) + " blocks from block " + std::to_string(first) +
            " as used in the volume bitmap",
        block_offset(first));
}

}  // namespace dc::fs::detail
