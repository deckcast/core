// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "hfs_checker.hpp"

#include "le_bytes.hpp"

#include <algorithm>
#include <array>
#include <tuple>

namespace dc::fs::detail {

namespace {

/// The deepest B-tree that the check walks. HFS and HFS+ trees have at most 8 levels in practice.
constexpr u32 kMaxTreeDepth = 16;
using namespace btree;
/// The catalog node ID of the bad block file, which has only overflow extents.
constexpr u32 kBadBlockFile = 5;

/// Gives a table that reverses the bits of a byte.
constexpr std::array<u8, 256> reversed_bits() {
    std::array<u8, 256> t{};
    for (u32 i = 0; i < 256; ++i) {
        u32 r = 0;
        for (u32 b = 0; b < 8; ++b) {
            r |= ((i >> b) & 1U) << (7U - b);
        }
        t[i] = static_cast<u8>(r);
    }
    return t;
}

constexpr std::array<u8, 256> kReversed = reversed_bits();

}  // namespace

/// Adds the overflow runs in the order of their first file block. Each record must start where the runs before it
/// end, and the runs must hold the blocks of the fork.
HfsTreeChecker::BlockRuns HfsTreeChecker::full_runs(u32 cnid, u8 fork, const BlockRuns& first, u32 blocks, u64& valid,
                                                    bool& gap) {
    BlockRuns runs;
    u64 sum = 0;
    bool in_place = true;
    gap = false;
    valid = 0;
    /// Adds the runs of one extent record. fsck_hfs ends the fork at an empty extent: a used extent after it is not
    /// valid.
    const auto take = [&](const BlockRuns& record) {
        bool empty = false;
        for (const auto& r : record) {
            if (r.second == 0) {
                empty = true;
                gap = gap || r.first != 0;  // An empty extent has the start block 0.
                continue;
            }
            if (empty) {
                gap = true;
                in_place = false;
            }
            runs.push_back(r);
            sum += r.second;
            in_place = in_place && u64{r.first} + r.second <= blocks_;
            valid += in_place ? r.second : 0U;
        }
    };
    take(first);
    if (const auto it = overflow_.find({cnid, fork}); it != overflow_.end()) {
        overflow_used_.insert(it->first);
        for (const auto& [start, more] : it->second) {
            if (start != sum) {
                add(FindingLevel::problem, "fork-extents",
                    fork_text(cnid, fork) + " has an overflow extent record from file block " + std::to_string(start) +
                        ", but its runs before it hold " + std::to_string(sum) + " blocks");
                in_place = false;
            }
            take(more);
        }
    }
    if (gap) {
        add(FindingLevel::problem, "fork-extents",
            fork_text(cnid, fork) + " has an empty extent with a start block or before a used extent: the fork " +
                "ends at the empty extent");
    }
    if (sum != blocks) {
        add(FindingLevel::problem, "fork-extents",
            fork_text(cnid, fork) + " gives " + std::to_string(blocks) + " allocation blocks, but its extents hold " +
                std::to_string(sum));
    }
    return runs;
}

/// Checks the size against the blocks, then adds each run that is in the volume to the ledger.
HfsTreeChecker::BlockRuns HfsTreeChecker::add_fork(u32 cnid, u8 fork, u64 size, u32 blocks, const BlockRuns& first) {
    u64 valid = 0;
    bool gap = false;
    const BlockRuns runs = full_runs(cnid, fork, first, blocks, valid, gap);
    u64 counted = 0;
    for (const auto& r : runs) {
        counted += r.second;
    }
    if (repairing() && (gap || valid != counted || counted != blocks || size > u64{blocks} * block_size_)) {
        repair_fork(ForkState{cnid, fork, size, blocks, counted, valid, gap});
    }
    if (size > u64{blocks} * block_size_) {
        add(FindingLevel::problem, "fork-size",
            fork_text(cnid, fork) + " has " + std::to_string(size) + " bytes, but only " + std::to_string(blocks) +
                " allocation blocks: the end of the fork is missing");
    }
    for (const auto& [start, count] : runs) {
        if (u64{start} + count > blocks_) {
            add(FindingLevel::problem, "block-invalid",
                fork_text(cnid, fork) + " uses " + std::to_string(count) + " blocks from block " +
                    std::to_string(start) + ", which are not in the volume");
            continue;
        }
        ledger_.add(start, count, cnid);
    }
    return runs;
}

/// Reads the runs of the file up to its size, then reads the header record of node 0.
bool HfsTreeChecker::load_tree(BTree& tree, const BlockRuns& runs, u64 size) {
    const std::string name = std::string("The ") + tree.name + " file";
    if (size > options().max_metadata_bytes) {
        add(FindingLevel::problem, "btree-read", name + " is larger than the limit of the check");
        return false;
    }
    tree.bytes.assign(static_cast<usize>(size), 0);
    u64 done = 0;
    for (const auto& [start, count] : runs) {
        if (done == size) {
            break;
        }
        if (u64{start} + count > blocks_) {
            return false;  // add_fork() gave the finding.
        }
        const u64 n = std::min<u64>(u64{count} * block_size_, size - done);
        tree.places.emplace_back(block_offset(start), n);
        if (!read(block_offset(start),
                  std::span<u8>(tree.bytes).subspan(static_cast<usize>(done), static_cast<usize>(n)))
                 .ok()) {
            add(FindingLevel::problem, "btree-read", name + " cannot be read", block_offset(start));
            return false;
        }
        done += n;
    }
    if (done < size || size < 512 || static_cast<s8>(tree.bytes[8]) != kHeaderNode) {
        add(FindingLevel::problem, "btree-header", name + " has no header node", tree_offset(tree, 0));
        return false;
    }
    const u8* h = tree.bytes.data() + kDescriptorBytes;
    tree.depth = be16(h);
    tree.root = be32(h + 2);
    tree.leaf_records = be32(h + 6);
    tree.first_leaf = be32(h + 10);
    tree.last_leaf = be32(h + 14);
    tree.node_size = be16(h + 18);
    tree.max_key = be16(h + 20);
    tree.total_nodes = be32(h + 22);
    tree.free_nodes = be32(h + 26);
    tree.clump = be32(h + 32);
    tree.compare_type = h[37];
    tree.attributes = be32(h + 38);
    const u32 ns = tree.node_size;
    if (ns < 512 || ns > 32768 || (ns & (ns - 1)) != 0 || ns > size) {
        add(FindingLevel::problem, "btree-header", name + " gives the node size " + std::to_string(ns),
            tree_offset(tree, 0));
        return false;
    }
    if (u64{tree.total_nodes} * ns != size / ns * ns) {
        add(FindingLevel::problem, "btree-header",
            name + " gives " + std::to_string(tree.total_nodes) + " nodes, but has bytes for " +
                std::to_string(size / ns),
            tree_offset(tree, 0));
        tree.total_nodes = std::min(tree.total_nodes, static_cast<u32>(size / ns));
        need_rebuild(tree, "btree-header");
    }
    if (tree.expected_max_key != 0 && tree.max_key != tree.expected_max_key) {
        add(FindingLevel::problem, "btree-header",
            name + " gives the largest key length " + std::to_string(tree.max_key) + ", but the tree has " +
                std::to_string(tree.expected_max_key),
            tree_offset(tree, 0));
        tree.max_key = tree.expected_max_key;
        need_rebuild(tree, "btree-header");
    }
    // The B-tree type is 0 (kHFSBTreeType), 128 (kUserBTreeType) or 255 (kReservedBTreeType), and the reserved
    // fields of the header record are zero.
    const u8 type = h[36];
    if ((type != 0 && type != 128 && type != 255) || be16(h + 30) != 0 ||
        std::any_of(h + 42, h + 106, [](u8 b) { return b != 0; })) {
        add(FindingLevel::problem, "btree-header",
            name + " has the B-tree type " + std::to_string(type) + " or reserved fields that are not zero",
            tree_offset(tree, 0));
        need_rebuild(tree, "btree-header");
    }
    if (tree.depth > kMaxTreeDepth) {
        add(FindingLevel::problem, "btree-header", name + " gives the depth " + std::to_string(tree.depth),
            tree_offset(tree, 0));
        return false;
    }
    tree.loaded = true;
    // The header node has three records: the header record, the user data record and the map record.
    const u8* n = tree.bytes.data();
    if (n[9] != 0 || be16(n + 10) != 3 || be16(n + ns - 2) != kDescriptorBytes ||
        be16(n + ns - 4) != kHeaderMapAt - kUserDataBytes || be16(n + ns - 6) != kHeaderMapAt ||
        be16(n + ns - 8) != ns - 8) {
        add(FindingLevel::problem, "btree-header",
            name + " has a header node with a height, a record count or record offsets that are not valid",
            tree_offset(tree, 0));
        need_rebuild(tree, "btree-header");
    }
    return true;
}

/// The offsets of the records are at the end of the node, the first one last. The key starts with its length; an
/// index record of a tree without variable index keys has a key of the largest length. The data starts at an even
/// byte.
bool HfsTreeChecker::record_of(const BTree& tree, std::span<const u8> node, u16 count, u16 i, bool index,
                               std::span<const u8>& key, std::span<const u8>& data) const {
    const usize ns = tree.node_size;
    const usize start = be16(node.data() + ns - 2 * (usize{i} + 1));
    const usize end = be16(node.data() + ns - 2 * (usize{i} + 2));
    if (start < kDescriptorBytes || end <= start || end > ns - 2 * (usize{count} + 1)) {
        return false;
    }
    const std::span<const u8> rec = node.subspan(start, end - start);
    const bool big = big_keys();
    const usize length_bytes = big ? 2 : 1;
    if (rec.size() < length_bytes) {
        return false;
    }
    usize key_bytes = length_bytes + (big ? be16(rec.data()) : rec[0]);
    if (index && (tree.attributes & kVariableIndexKeys) == 0) {
        key_bytes = length_bytes + tree.max_key;
    }
    const usize data_at = (key_bytes + 1) & ~usize{1};
    if (key_bytes > rec.size() || data_at > rec.size()) {
        return false;
    }
    key = rec.first(key_bytes);
    data = rec.subspan(data_at);
    return true;
}

/// Checks the descriptor, then each record: the keys in order, the index key against the first key of its child,
/// and each child one level lower.
void HfsTreeChecker::walk_node(BTree& tree, u32 node, u32 height, std::span<const u8> parent_key,
                               std::vector<u8>& visited, std::vector<std::vector<u32>>& levels,
                               std::vector<u8>& last_key, u32& leaf_count) {
    const std::string name = std::string("The ") + tree.name + " B-tree";
    const u64 node_at = u64{node} * tree.node_size;
    if (node == 0 || node >= tree.total_nodes) {
        add(FindingLevel::problem, "btree-node", name + " names node " + std::to_string(node) + ", which is not in it");
        damage(tree, "btree-node");
        return;
    }
    if (visited[node] != 0) {
        add(FindingLevel::problem, "btree-links", name + " reaches node " + std::to_string(node) + " two times",
            tree_offset(tree, node_at));
        damage(tree, "btree-links");
        return;
    }
    visited[node] = 1;
    const std::span<const u8> n(tree.bytes.data() + node_at, tree.node_size);
    const auto kind = static_cast<s8>(n[8]);
    const u16 count = be16(n.data() + 10);
    const bool leaf = height == 1;
    if (kind != (leaf ? kLeafNode : kIndexNode) || n[9] != height || count == 0 ||
        kDescriptorBytes + 2 * (usize{count} + 1) > tree.node_size) {
        add(FindingLevel::problem, "btree-node",
            name + " has node " + std::to_string(node) + " with the kind " + std::to_string(kind) + ", the height " +
                std::to_string(n[9]) + " and " + std::to_string(count) + " records; the tree needs a " +
                (leaf ? "leaf" : "index node") + " of height " + std::to_string(height),
            tree_offset(tree, node_at));
        damage(tree, "btree-node");
        return;
    }
    levels[height].push_back(node);
    std::span<const u8> prev;
    for (u16 i = 0; i < count; ++i) {
        std::span<const u8> key;
        std::span<const u8> data;
        if (!record_of(tree, n, count, i, !leaf, key, data)) {
            add(FindingLevel::problem, "btree-node",
                name + " has node " + std::to_string(node) + " with a record offset or key length that is not valid",
                tree_offset(tree, node_at));
            damage(tree, "btree-node");
            return;
        }
        if (i == 0 && !parent_key.empty() && compare_keys(tree, parent_key, key) > 0 &&
            compare_keys(tree, parent_key, key) != kOrderUnknown) {
            add(FindingLevel::problem, "btree-order",
                name + " has an index key after the first key of its node " + std::to_string(node),
                tree_offset(tree, node_at));
            need_rebuild(tree, "btree-order");
        }
        const std::span<const u8> before = leaf ? std::span<const u8>(last_key) : prev;
        if (!before.empty() && !(leaf && last_key.empty())) {
            const int c = compare_keys(tree, before, key);
            if (c == 0) {
                add(FindingLevel::problem, tree.kind == TreeKind::catalog ? "name-duplicate" : "key-duplicate",
                    name + " has two records with the same key in node " + std::to_string(node),
                    tree_offset(tree, node_at));
                tree.unsorted = true;
                need_rebuild(tree, tree.kind == TreeKind::catalog ? "name-duplicate" : "key-duplicate");
            } else if (c > 0 && c != kOrderUnknown) {
                add(FindingLevel::problem, "btree-order",
                    name + " has keys that are not in order in node " + std::to_string(node),
                    tree_offset(tree, node_at));
                tree.unsorted = true;
                need_rebuild(tree, "btree-order");
            }
        }
        prev = key;
        if (leaf) {
            last_key.assign(key.begin(), key.end());
            ++leaf_count;
            current_record_ = kNoRecord;
            if (repairing()) {
                tree.records.push_back(LeafRecord{std::vector<u8>(key.begin(), key.end()),
                                                  std::vector<u8>(data.begin(), data.end()),
                                                  node_at + static_cast<u64>(data.data() - n.data()), false});
                current_record_ = tree.records.size() - 1;
            }
            leaf_record(tree, key, data, tree_offset(tree, node_at + static_cast<u64>(key.data() - n.data())));
            current_record_ = kNoRecord;
            continue;
        }
        if (data.size() < 4) {
            add(FindingLevel::problem, "btree-node",
                name + " has an index record without a child in node " + std::to_string(node),
                tree_offset(tree, node_at));
            damage(tree, "btree-node");
            return;
        }
        walk_node(tree, be32(data.data()), height - 1, key, visited, levels, last_key, leaf_count);
        if (stopped()) {
            return;
        }
    }
}

/// The map is the third record of the header node, then the record of each map node in the forward link chain.
std::vector<u8> HfsTreeChecker::node_map(BTree& tree) {
    std::vector<u8> map;
    const usize ns = tree.node_size;
    tree.map_places.clear();
    tree.map_nodes.clear();
    /// Adds record r of node `at` with count records to the map.
    const auto take = [&](u32 at, u16 count, u16 r) {
        const std::span<const u8> n(tree.bytes.data() + u64{at} * ns, ns);
        const usize start = be16(n.data() + ns - 2 * (usize{r} + 1));
        const usize end = be16(n.data() + ns - 2 * (usize{r} + 2));
        if (r >= count || start < kDescriptorBytes || end < start || end > ns - 2 * (usize{count} + 1)) {
            return false;
        }
        map.insert(map.end(), n.begin() + static_cast<std::ptrdiff_t>(start),
                   n.begin() + static_cast<std::ptrdiff_t>(end));
        tree.map_places.emplace_back(u64{at} * ns + start, end - start);
        return true;
    };
    const std::span<const u8> header(tree.bytes.data(), ns);
    if (!take(0, be16(header.data() + 10), 2)) {
        // load_tree() gave the finding: the map record is at its usual place.
        map.assign(header.begin() + kHeaderMapAt, header.end() - 8);
        tree.map_places.emplace_back(kHeaderMapAt, ns - 8 - kHeaderMapAt);
    }
    std::vector<u8> seen(tree.total_nodes, 0);
    for (u32 node = be32(header.data()); node != 0;) {
        const std::span<const u8> n(tree.bytes.data() + u64{node} * ns, ns);
        if (node >= tree.total_nodes || seen[node] != 0 || static_cast<s8>(n[8]) != kMapNode ||
            !take(node, be16(n.data() + 10), 0)) {
            add(FindingLevel::problem, "btree-map",
                std::string("The ") + tree.name + " B-tree has a map node chain that is not valid at node " +
                    std::to_string(node),
                tree_offset(tree, 0));
            need_rebuild(tree, "btree-map");
            break;
        }
        seen[node] = 1;
        tree.map_nodes.push_back(node);
        node = be32(n.data());
    }
    return map;
}

/// Walks the tree from the root, then compares the levels, the counts and the map with what the walk found.
void HfsTreeChecker::check_tree(BTree& tree) {
    const std::string name = std::string("The ") + tree.name + " B-tree";
    std::vector<u8> visited(tree.total_nodes, 0);
    std::vector<std::vector<u32>> levels(tree.depth + 1);
    std::vector<u8> last_key;
    u32 leaf_count = 0;
    if (tree.total_nodes > 0) {
        visited[0] = 1;
    }
    if (tree.root != 0) {
        if (tree.depth == 0) {
            add(FindingLevel::problem, "btree-header", name + " has a root node, but the depth 0",
                tree_offset(tree, 0));
            damage(tree, "btree-header");
        } else {
            walk_node(tree, tree.root, tree.depth, {}, visited, levels, last_key, leaf_count);
        }
    } else if (tree.depth != 0 || tree.leaf_records != 0) {
        add(FindingLevel::problem, "btree-header", name + " has no root node, but gives records", tree_offset(tree, 0));
        damage(tree, "btree-header");
    }

    // The sibling links of each level.
    for (u32 h = 1; h < levels.size(); ++h) {
        const auto& level = levels[h];
        for (usize i = 0; i < level.size(); ++i) {
            const u8* n = tree.bytes.data() + u64{level[i]} * tree.node_size;
            const u32 want_next = i + 1 < level.size() ? level[i + 1] : 0;
            const u32 want_prev = i > 0 ? level[i - 1] : 0;
            if (be32(n) != want_next || be32(n + 4) != want_prev) {
                add(FindingLevel::problem, "btree-links",
                    name + " has node " + std::to_string(level[i]) + " with sibling links that are not the nodes " +
                        "beside it",
                    tree_offset(tree, u64{level[i]} * tree.node_size));
                need_rebuild(tree, "btree-links");
            }
        }
    }
    if (!levels.empty() && levels.size() > 1 && !levels[1].empty() &&
        (tree.first_leaf != levels[1].front() || tree.last_leaf != levels[1].back())) {
        add(FindingLevel::problem, "btree-links",
            name + " gives the first and last leaf nodes " + std::to_string(tree.first_leaf) + " and " +
                std::to_string(tree.last_leaf) + ", but they are " + std::to_string(levels[1].front()) + " and " +
                std::to_string(levels[1].back()),
            tree_offset(tree, 0));
        need_rebuild(tree, "btree-links");
    }
    if (leaf_count != tree.leaf_records && !report_.cancelled) {
        add(FindingLevel::warning, "btree-record-count",
            name + " gives " + std::to_string(tree.leaf_records) + " leaf records, but has " +
                std::to_string(leaf_count),
            tree_offset(tree, 0));
        need_rebuild(tree, "btree-record-count");
    }

    // The node map against the nodes in use.
    const std::vector<u8> map = node_map(tree);
    if (u64{map.size()} * 8 < tree.total_nodes) {
        add(FindingLevel::problem, "btree-map",
            name + " has a map of " + std::to_string(map.size() * 8) + " nodes for " +
                std::to_string(tree.total_nodes) + " nodes",
            tree_offset(tree, 0));
        need_rebuild(tree, "btree-map");
    }
    if (repairing()) {
        tree.visited = visited;
    }
    // Map nodes are in use too.
    for (u32 node = be32(tree.bytes.data()), guard = 0;
         node != 0 && node < tree.total_nodes && guard < tree.total_nodes; ++guard) {
        visited[node] = 1;
        node = be32(tree.bytes.data() + u64{node} * tree.node_size);
    }
    u32 marked = 0;
    u32 free_in_use = 0;
    u32 lost = 0;
    // The bits past the last node are 0.
    for (u64 node = tree.total_nodes; node < u64{map.size()} * 8; ++node) {
        lost += msb_bit(map, node) ? 1U : 0U;
    }
    for (u32 node = 0; node < tree.total_nodes; ++node) {
        const bool in_map = msb_bit(map, node);
        marked += in_map ? 1U : 0U;
        if (visited[node] != 0 && !in_map) {
            ++free_in_use;
        } else if (visited[node] == 0 && in_map) {
            ++lost;
        }
    }
    // fsck_hfs erases free nodes. A free node with data can hold the records of deleted files.
    u32 not_erased = 0;
    for (u32 node = 0; node < tree.total_nodes; ++node) {
        if (visited[node] == 0 && !msb_bit(map, node)) {
            const u8* n = tree.bytes.data() + u64{node} * tree.node_size;
            not_erased += std::any_of(n, n + tree.node_size, [](u8 b) { return b != 0; }) ? 1U : 0U;
        }
    }
    if (not_erased != 0) {
        add(FindingLevel::info, "btree-free-node-data",
            name + " has " + std::to_string(not_erased) +
                " free nodes that are not erased: they can hold records of deleted files",
            tree_offset(tree, 0));
        need_rebuild(tree, "btree-free-node-data");  // fsck_hfs erases them.
    }
    if (free_in_use != 0) {
        add(FindingLevel::problem, "btree-map",
            name + " has " + std::to_string(free_in_use) + " nodes in use that its map gives as free",
            tree_offset(tree, 0));
        need_rebuild(tree, "btree-map");
    }
    if (lost != 0 && !report_.cancelled) {
        add(FindingLevel::warning, "btree-map-lost",
            name + " has " + std::to_string(lost) + " nodes that its map gives as used, but the tree does not use",
            tree_offset(tree, 0));
        need_rebuild(tree, "btree-map-lost");
    }
    if (tree.free_nodes != tree.total_nodes - marked) {
        add(FindingLevel::warning, "btree-free-count",
            name + " gives " + std::to_string(tree.free_nodes) + " free nodes, but its map gives " +
                std::to_string(tree.total_nodes - marked),
            tree_offset(tree, 0));
        need_rebuild(tree, "btree-free-count");
    }
}

/// Keeps the first record of each catalog node ID; a second one is damage.
void HfsTreeChecker::add_item(u32 cnid, CatalogItem item) {
    const u64 offset = item.offset;
    if (!items_.emplace(cnid, std::move(item)).second) {
        add(FindingLevel::problem, "cnid-duplicate",
            "Two catalog records have the catalog node ID " + std::to_string(cnid), offset);
    }
}

/// Keeps the first thread of each catalog node ID; a second one is damage.
void HfsTreeChecker::add_thread(u32 cnid, ThreadRecord thread, u64 offset) {
    thread.offset = offset;
    if (!threads_.emplace(cnid, std::move(thread)).second) {
        add(FindingLevel::problem, "cnid-duplicate",
            "Two thread records have the catalog node ID " + std::to_string(cnid), offset);
    }
}

/// The checks of the "catalog hierarchy" phase of fsck_hfs, and the counts of the volume information.
void HfsTreeChecker::check_hierarchy(u64 header_files, u64 header_folders, u32 next_id, bool ids_reused) {
    const auto root = items_.find(kRootFolder);
    if (root == items_.end() || !root->second.folder || root->second.parent != kRootParent) {
        add(FindingLevel::problem, "root-invalid", "The catalog has no root folder record (ID 2 in folder 1)");
    }
    u64 files = 0;
    u64 folders = 0;
    u32 largest = 0;
    for (auto& [cnid, item] : items_) {
        largest = std::max(largest, cnid);
        (item.folder ? folders : files) += 1;
        if (cnid < kFirstUserId && cnid != kRootFolder) {
            add(FindingLevel::problem, "cnid-invalid",
                "A catalog record has the reserved catalog node ID " + std::to_string(cnid), item.offset);
        }
        if (cnid == kRootFolder) {
            continue;
        }
        const auto parent = items_.find(item.parent);
        if (parent == items_.end() || !parent->second.folder) {
            add(FindingLevel::problem, "parent-missing",
                "The catalog record of " + name_text(item.name) + " (ID " + std::to_string(cnid) + ") is in folder " +
                    std::to_string(item.parent) + ", which has no folder record",
                item.offset);
            if (may_fix()) {
                repair_item(cnid, ItemFix::reconnect, 0);
            }
            continue;
        }
        ++parent->second.children;
        parent->second.subfolders += item.folder ? 1U : 0U;
    }
    // The counts wait until the end: a move to lost+found changes them.
    std::vector<std::tuple<u32, ItemFix, u32>> counts;
    for (const auto& [cnid, item] : items_) {
        if (item.folder && item.valence != item.children) {
            add(FindingLevel::warning, "folder-valence",
                "The folder " + describe(cnid) + " gives " + std::to_string(item.valence) + " items, but has " +
                    std::to_string(item.children),
                item.offset);
            counts.emplace_back(cnid, ItemFix::valence, item.children);
        }
        if (item.folder && item.has_folder_count && item.folder_count != item.subfolders) {
            add(FindingLevel::warning, "folder-count",
                "The folder " + describe(cnid) + " gives " + std::to_string(item.folder_count) + " folders, but has " +
                    std::to_string(item.subfolders),
                item.offset);
            counts.emplace_back(cnid, ItemFix::folder_count, item.subfolders);
        }
        const auto thread = threads_.find(cnid);
        if (thread == threads_.end()) {
            if (item.needs_thread) {
                add(FindingLevel::problem, "thread-missing", describe(cnid) + " has no thread record", item.offset);
                if (may_fix()) {
                    repair_item(cnid, ItemFix::thread_missing, 0);
                }
            }
        } else if (thread->second.parent != item.parent || thread->second.name != item.name ||
                   thread->second.folder != item.folder) {
            add(FindingLevel::problem, "thread-invalid",
                "The thread record of " + describe(cnid) + " does not give the folder and the name of its record",
                thread->second.offset);
            if (may_fix()) {
                repair_item(cnid, ItemFix::thread_invalid, 0);
            }
        }
    }
    for (const auto& [cnid, thread] : threads_) {
        if (!items_.contains(cnid)) {
            add(FindingLevel::problem, "thread-orphan",
                "The thread record of ID " + std::to_string(cnid) + " (" + name_text(thread.name) +
                    ") has no file or folder record",
                thread.offset);
            if (may_fix()) {
                repair_item(cnid, ItemFix::thread_orphan, 0);
            }
        }
    }

    // Each folder must reach the root through its parents: a loop of folders does not.
    std::unordered_map<u32, u8> state;  // 1: reaches the root, 2: does not.
    state[kRootFolder] = 1;
    u32 first_unreachable = 0;
    for (const auto& [cnid, item] : items_) {
        if (!item.folder || state.contains(cnid)) {
            continue;
        }
        std::vector<u32> chain;
        u32 at = cnid;
        u8 result = 2;
        while (chain.size() <= items_.size()) {
            if (const auto s = state.find(at); s != state.end()) {
                result = s->second;
                break;
            }
            const auto it = items_.find(at);
            if (it == items_.end() || !it->second.folder) {
                break;
            }
            chain.push_back(at);
            at = it->second.parent;
        }
        for (const u32 c : chain) {
            state[c] = result;
        }
        if (result == 2 && items_.contains(items_.at(cnid).parent)) {
            add(FindingLevel::problem, "unreachable",
                "No path of folders from the root reaches the folder " + name_text(item.name) + " (ID " +
                    std::to_string(cnid) + ")",
                item.offset);
            first_unreachable = first_unreachable == 0 ? cnid : std::min(first_unreachable, cnid);
        }
    }
    // One folder of a loop goes to lost+found in a pass; the next pass checks the rest of the loop.
    if (first_unreachable != 0 && may_fix()) {
        repair_item(first_unreachable, ItemFix::reconnect, 0);
    }

    report_.stats.files = files;
    report_.stats.folders = folders;
    report_.stats.records = items_.size() + threads_.size();
    report_.stats.records_in_use = items_.size();
    if (files != header_files) {
        add(FindingLevel::warning, "volume-file-count",
            "The volume header gives " + std::to_string(header_files) + " files, but the catalog has " +
                std::to_string(files));
    }
    const u64 counted_folders = folders > 0 ? folders - (root != items_.end() ? 1 : 0) : 0;
    if (counted_folders != header_folders) {
        add(FindingLevel::warning, "volume-folder-count",
            "The volume header gives " + std::to_string(header_folders) + " folders, but the catalog has " +
                std::to_string(counted_folders));
    }
    const bool next_wrong = !ids_reused && largest >= next_id;
    if (next_wrong) {
        add(FindingLevel::problem, "next-catalog-id",
            "The catalog has the catalog node ID " + std::to_string(largest) + ", but the volume header gives " +
                std::to_string(next_id) + " as the next free ID");
    }
    if (!may_fix()) {
        return;
    }
    if (next_wrong) {
        repair_counts(header_files, header_folders, largest + 1);
    }
    if (rescan_) {
        return;  // The items move in this pass: the next pass counts them.
    }
    for (const auto& [cnid, fix, value] : counts) {
        repair_item(cnid, fix, value);
    }
    if (files != header_files || counted_folders != header_folders) {
        repair_counts(files, counted_folders, next_wrong ? largest + 1 : next_id);
    }
}

/// The bad block file has only overflow extents; other overflow extents that no fork used are orphans. Their blocks
/// go to the ledger, so that the bitmap compare does not also give them as lost.
void HfsTreeChecker::check_overflow_orphans() {
    for (const auto& [key, records] : overflow_) {
        if (overflow_used_.contains(key)) {
            continue;
        }
        u64 sum = 0;
        for (const auto& [start, runs] : records) {
            for (const auto& [first, count] : runs) {
                if (count != 0 && u64{first} + count <= blocks_) {
                    ledger_.add(first, count, key.first);
                    sum += count;
                }
            }
        }
        if (key.first == kBadBlockFile) {
            add(FindingLevel::info, "bad-blocks", "The bad block file has " + std::to_string(sum) + " blocks");
            continue;
        }
        add(FindingLevel::warning, "extent-orphan",
            "The extents overflow file has " + std::to_string(sum) + " blocks of a fork of ID " +
                std::to_string(key.first) + ", which has no catalog record");
        if (const auto refs = overflow_records_.find(key);
            may_fix() && extents_tree_ != nullptr && refs != overflow_records_.end()) {
            for (const auto& [start, record] : refs->second) {
                drop_record(*extents_tree_, record);
            }
            fix("extent-orphan",
                "Removed the extent records of " + std::to_string(sum) + " blocks of ID " + std::to_string(key.first) +
                    ", which has no catalog record: the next pass frees the blocks",
                0);
        }
    }
}

/// Turns the bitmap to the bit order of the base class (bit 0 is the low bit of byte 0), then compares it.
void HfsTreeChecker::check_bitmap(std::span<const u8> bitmap, const std::vector<LedgerExtent>& reserved,
                                  u64 header_free) {
    std::vector<u8> bits((usize{blocks_} + 7) / 8, 0);
    const usize n = std::min(bits.size(), bitmap.size());
    for (usize i = 0; i < n; ++i) {
        bits[i] = kReversed[bitmap[i]];
    }
    if ((blocks_ & 7U) != 0 && !bits.empty()) {
        bits.back() &= static_cast<u8>((1U << (blocks_ & 7U)) - 1U);
    }
    if (repairing()) {
        bitmap_.assign(bitmap.begin(), bitmap.begin() + static_cast<std::ptrdiff_t>(n));
        bitmap_.resize(bits.size(), 0);
        bitmap_fixed_ = bitmap_;
        reserved_ = reserved;
    }
    check_allocation(
        ledger_, bits, blocks_, reserved, [this](u64 owner) { return describe(owner); },
        [this](u64 block) { return block_offset(block); });
    const u64 free = blocks_ - count_set_bits(bits, blocks_);
    if (free != header_free) {
        add(FindingLevel::warning, "volume-free-count",
            "The volume header gives " + std::to_string(header_free) + " free blocks, but the bitmap gives " +
                std::to_string(free));
    }
}

/// Names the special files by their catalog node IDs.
std::string HfsTreeChecker::fork_text(u32 cnid, u8 fork) const {
    switch (cnid) {
        case 3: return "The extents overflow file";
        case 4: return "The catalog file";
        case 5: return "The bad block file";
        case 6: return "The allocation file";
        case 7: return "The startup file";
        case 8: return "The attributes file";
        default: return std::string(fork == kDataFork ? "The data fork of " : "The resource fork of ") + describe(cnid);
    }
}

/// Follows the parents up to the root, with a limit for a loop.
std::string HfsTreeChecker::describe(u64 cnid) const {
    if (cnid == ~u64{0}) {
        return "The file system";
    }
    if (cnid == kRootFolder) {
        return "/";
    }
    std::vector<std::string> parts;
    u64 at = cnid;
    while (at != kRootFolder && parts.size() < 64) {
        const auto it = items_.find(static_cast<u32>(at));
        if (it == items_.end()) {
            if (parts.empty()) {
                return "ID " + std::to_string(cnid);
            }
            parts.push_back("?");
            break;
        }
        parts.push_back(name_text(it->second.name));
        at = it->second.parent;
    }
    std::string out;
    for (auto p = parts.rbegin(); p != parts.rend(); ++p) {
        out += "/" + *p;
    }
    return out;
}

/// Walks the runs of the file to the byte.
u64 HfsTreeChecker::tree_offset(const BTree& tree, u64 at) noexcept {
    for (const auto& [offset, bytes] : tree.places) {
        if (at < bytes) {
            return offset + at;
        }
        at -= bytes;
    }
    return 0;
}

}  // namespace dc::fs::detail
