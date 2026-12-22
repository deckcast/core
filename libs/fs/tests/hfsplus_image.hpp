// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A small HFS+ image writer for the tests and the benchmarks, from Apple TN1150: a volume header, a catalog B-tree
/// with leaf nodes and index nodes, an extents overflow B-tree, and files with one or many extents. It is not an HFS+
/// writer of dc_fs: it writes only what the reader needs. The catalog sorts names by their UTF-16 units, which is the
/// order of HFSX with binary compare; the reader does not compare names.

#include <deckcast/base/types.hpp>

#include <algorithm>
#include <map>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace dc::fs::test {

/// A file or a folder of the test image.
struct HfsPlusTestEntry {
    u32 parent{2};                ///< The catalog node ID of the parent folder (2 is the root folder).
    u32 id{16};                   ///< The catalog node ID (16 and up).
    std::u16string name;          ///< The name.
    bool folder{false};           ///< True for a folder.
    std::vector<u8> data;         ///< The data fork of a file (the target of a symbolic link).
    std::vector<u8> resource;     ///< The resource fork of a file.
    std::string type{"TEXT"};     ///< The Finder type of a file.
    std::string creator{"ttxt"};  ///< The Finder creator of a file.
    u16 finder_flags{0};          ///< The Finder flags.
    u16 mode{0};                  ///< The POSIX mode (0xA1ED for a symbolic link).
    u32 special{0};               ///< The node number of a hard link (BSD info special).
    u8 owner_flags{0};            ///< The BSD owner flags (0x20: compressed by macOS).
    bool fragmented{false};       ///< The data fork gets one run per allocation block (more than eight runs).
};

/// The options of the test image.
struct HfsPlusTestOptions {
    std::u16string label{u"Test HD"};  ///< The volume name.
    u32 node_size{512};                ///< The bytes of a catalog node; small nodes make index nodes.
    bool hfsx{false};                  ///< Write an HFSX volume with binary compare.
    bool journaled{false};             ///< Set the journaled attribute.
};

/// Writes a big-endian value of n bytes into a buffer.
inline void hfsp_put(std::vector<u8>& b, usize at, u64 v, usize n) {
    for (usize i = 0; i < n; ++i) {
        b[at + i] = static_cast<u8>(v >> (8 * (n - 1 - i)));
    }
}

/// Makes a catalog key: the key length, the parent ID and the name (HFSUniStr255).
inline std::vector<u8> hfsp_key(u32 parent, const std::u16string& name) {
    std::vector<u8> k(8 + 2 * name.size(), 0);
    hfsp_put(k, 0, k.size() - 2, 2);
    hfsp_put(k, 2, parent, 4);
    hfsp_put(k, 6, name.size(), 2);
    for (usize i = 0; i < name.size(); ++i) {
        hfsp_put(k, 8 + 2 * i, name[i], 2);
    }
    return k;
}

/// Makes B-tree nodes from records (each a key and its data, in key order): leaf nodes, then index levels up to one
/// root. Node 0 is left for the header node. It gives the nodes, the root, the depth, the first and the last leaf.
struct HfsPlusTree {
    std::vector<std::vector<u8>> nodes;  ///< All nodes; node 0 is the header node.
    u32 root{0};                         ///< The root node.
    u32 depth{0};                        ///< The levels.
    u32 first_leaf{0};                   ///< The first leaf node.
    u32 last_leaf{0};                    ///< The last leaf node.
    u32 leaf_records{0};                 ///< The leaf records.
};

/// Packs records into nodes of one level: kind -1 for leaves, 0 for index nodes. It gives the first key and the node
/// number of each node.
inline std::vector<std::pair<std::vector<u8>, u32>> hfsp_level(HfsPlusTree& tree, u32 node_size,
                                                               const std::vector<std::vector<u8>>& records,
                                                               const std::vector<usize>& key_bytes, s8 kind,
                                                               u8 height) {
    std::vector<std::pair<std::vector<u8>, u32>> firsts;
    usize i = 0;
    u32 previous = 0;
    while (i < records.size()) {
        std::vector<u8> n(node_size, 0);
        const auto number = static_cast<u32>(tree.nodes.size());
        usize at = 14;
        u16 count = 0;
        firsts.emplace_back(std::vector<u8>(records[i].begin(), records[i].begin() + static_cast<long>(key_bytes[i])),
                            number);
        while (i < records.size() && at + records[i].size() + 2 * (usize{count} + 2) <= node_size) {
            std::copy(records[i].begin(), records[i].end(), n.begin() + static_cast<long>(at));
            hfsp_put(n, node_size - 2 * (usize{count} + 1), at, 2);
            at += records[i].size();
            ++count;
            ++i;
        }
        hfsp_put(n, node_size - 2 * (usize{count} + 1), at, 2);
        hfsp_put(n, 4, previous, 4);
        n[8] = static_cast<u8>(kind);
        n[9] = height;
        hfsp_put(n, 10, count, 2);
        if (previous != 0) {
            hfsp_put(tree.nodes[previous], 0, number, 4);
        }
        previous = number;
        tree.nodes.push_back(std::move(n));
    }
    return firsts;
}

/// Builds a B-tree from records in key order. index_key gives true for variable-length index keys; else each index
/// key takes max_key bytes.
inline HfsPlusTree hfsp_tree(u32 node_size, const std::vector<std::pair<std::vector<u8>, std::vector<u8>>>& records,
                             bool variable_keys, u16 max_key) {
    HfsPlusTree tree;
    tree.nodes.emplace_back(node_size, 0);  // The header node, filled by the caller.
    if (records.empty()) {
        return tree;
    }
    std::vector<std::vector<u8>> leaf;
    std::vector<usize> key_bytes;
    for (const auto& [key, data] : records) {
        std::vector<u8> r = key;
        r.insert(r.end(), data.begin(), data.end());
        leaf.push_back(std::move(r));
        key_bytes.push_back(key.size());
    }
    tree.first_leaf = static_cast<u32>(tree.nodes.size());
    auto level = hfsp_level(tree, node_size, leaf, key_bytes, -1, 1);
    tree.last_leaf = static_cast<u32>(tree.nodes.size() - 1);
    tree.leaf_records = static_cast<u32>(records.size());
    tree.depth = 1;
    while (level.size() > 1) {
        std::vector<std::vector<u8>> index;
        std::vector<usize> index_keys;
        for (const auto& [key, child] : level) {
            std::vector<u8> r = key;
            if (!variable_keys) {
                r.resize(usize{max_key} + 2, 0);
                hfsp_put(r, 0, max_key, 2);
            }
            r.resize(r.size() + 4);
            hfsp_put(r, r.size() - 4, child, 4);
            index_keys.push_back(r.size() - 4);
            index.push_back(std::move(r));
        }
        ++tree.depth;
        level = hfsp_level(tree, node_size, index, index_keys, 0, static_cast<u8>(tree.depth));
    }
    tree.root = level.front().second;
    return tree;
}

/// Fills the header node of a tree (TN1150 "Header Record").
inline void hfsp_header_node(HfsPlusTree& tree, u32 node_size, u16 max_key, u8 compare, u32 attributes) {
    auto& n = tree.nodes[0];
    n[8] = 1;
    hfsp_put(n, 10, 3, 2);
    hfsp_put(n, 14, tree.depth, 2);
    hfsp_put(n, 16, tree.root, 4);
    hfsp_put(n, 20, tree.leaf_records, 4);
    hfsp_put(n, 24, tree.first_leaf, 4);
    hfsp_put(n, 28, tree.last_leaf, 4);
    hfsp_put(n, 32, node_size, 2);
    hfsp_put(n, 34, max_key, 2);
    hfsp_put(n, 36, tree.nodes.size(), 4);
    hfsp_put(n, 40, 0, 4);
    n[51] = compare;
    hfsp_put(n, 52, attributes, 4);
    // The offsets of the header record, the user data record, the map record and the free space.
    hfsp_put(n, node_size - 2, 14, 2);
    hfsp_put(n, node_size - 4, 120, 2);
    hfsp_put(n, node_size - 6, 248, 2);
    hfsp_put(n, node_size - 8, node_size - 8, 2);
    // The map record: all nodes of the tree are in use.
    for (usize i = 0; i < tree.nodes.size() && 248 + i / 8 < node_size - 8; ++i) {
        n[248 + i / 8] = static_cast<u8>(n[248 + i / 8] | (0x80U >> (i % 8)));
    }
}

/// Reads a big-endian u16.
inline u16 hfsp_get16(const u8* p) {
    return static_cast<u16>((p[0] << 8U) | p[1]);
}

/// Reads a big-endian u32.
inline u32 hfsp_get32(const u8* p) {
    return (u32{p[0]} << 24U) | (u32{p[1]} << 16U) | (u32{p[2]} << 8U) | p[3];
}

/// Compares two catalog names as HFS+ does for ASCII names (a NUL unit sorts last, letters without case), or as
/// HFSX with binary compare does.
inline bool hfsp_name_less(const std::vector<u8>& a, const std::vector<u8>& b, bool binary) {
    const auto unit = [&](const std::vector<u8>& k, usize i) {
        u32 u = hfsp_get16(&k[8 + 2 * i]);
        if (!binary) {
            u = u == 0 ? 0xFFFF : (u >= 'A' && u <= 'Z' ? u + 32 : u);
        }
        return u;
    };
    const u32 pa = hfsp_get32(&a[2]);
    const u32 pb = hfsp_get32(&b[2]);
    if (pa != pb) {
        return pa < pb;
    }
    const usize na = hfsp_get16(&a[6]);
    const usize nb = hfsp_get16(&b[6]);
    for (usize i = 0; i < std::min(na, nb); ++i) {
        if (unit(a, i) != unit(b, i)) {
            return unit(a, i) < unit(b, i);
        }
    }
    return na < nb;
}

/// Builds an HFS+ volume image with 512-byte allocation blocks: the catalog and extents overflow B-trees with their
/// node maps, the folder valences, the allocation file and the backup volume header, so that the consistency check
/// and fsck_hfs give it as clean.
inline std::vector<u8> build_hfsplus(const std::vector<HfsPlusTestEntry>& entries, const HfsPlusTestOptions& o = {}) {
    constexpr u32 kBlock = 512;
    constexpr u32 kDate = 3'900'000'000U;
    std::vector<u8> image(8 * kBlock, 0);
    u32 next = 8;  // Blocks 0 to 7: the boot blocks and the volume header.
    /// Gives n free blocks at the end of the image.
    const auto take = [&](u32 n) {
        const u32 at = next;
        next += n;
        image.resize(usize{next} * kBlock, 0);
        return at;
    };
    /// Writes a fork record (80 bytes) for runs of blocks.
    const auto put_fork = [](std::vector<u8>& b, usize at, u64 size, const std::vector<std::pair<u32, u32>>& runs) {
        u32 total = 0;
        for (const auto& r : runs) {
            total += r.second;
        }
        hfsp_put(b, at, size, 8);
        hfsp_put(b, at + 12, total, 4);
        for (usize i = 0; i < runs.size() && i < 8; ++i) {
            hfsp_put(b, at + 16 + i * 8, runs[i].first, 4);
            hfsp_put(b, at + 20 + i * 8, runs[i].second, 4);
        }
    };
    std::vector<std::pair<std::vector<u8>, std::vector<u8>>> overflow;  // Extents overflow records.
    std::vector<u32> gaps;  // The free blocks between the runs of fragmented files.
    /// Writes bytes into new blocks: one run, or one run per block with a gap after each (fragmented).
    const auto store = [&](const std::vector<u8>& bytes, bool fragmented, u32 id, u8 fork_type) {
        std::vector<std::pair<u32, u32>> runs;
        const u32 blocks = static_cast<u32>((bytes.size() + kBlock - 1) / kBlock);
        if (blocks == 0) {
            return runs;
        }
        if (!fragmented) {
            const u32 at = take(blocks);
            std::copy(bytes.begin(), bytes.end(), image.begin() + static_cast<long>(usize{at} * kBlock));
            runs.emplace_back(at, blocks);
        } else {
            for (u32 b = 0; b < blocks; ++b) {
                const u32 at = take(2);  // One block of data and one gap.
                gaps.push_back(at + 1);
                const usize from = usize{b} * kBlock;
                const usize n = std::min<usize>(kBlock, bytes.size() - from);
                std::copy_n(bytes.begin() + static_cast<long>(from), n,
                            image.begin() + static_cast<long>(usize{at} * kBlock));
                runs.emplace_back(at, 1);
            }
        }
        // Runs after the eighth go to extents overflow records of eight runs each.
        u32 start = 0;
        for (usize i = 0; i < runs.size(); ++i) {
            if (i >= 8 && i % 8 == 0) {
                std::vector<u8> key(12, 0);
                hfsp_put(key, 0, 10, 2);
                key[2] = fork_type;
                hfsp_put(key, 4, id, 4);
                hfsp_put(key, 8, start, 4);
                std::vector<u8> data(64, 0);
                for (usize k = 0; k < 8 && i + k < runs.size(); ++k) {
                    hfsp_put(data, k * 8, runs[i + k].first, 4);
                    hfsp_put(data, k * 8 + 4, runs[i + k].second, 4);
                }
                overflow.emplace_back(std::move(key), std::move(data));
            }
            start += runs[i].second;
        }
        return runs;
    };

    std::vector<std::pair<std::vector<u8>, std::vector<u8>>> records;
    /// Makes a thread record.
    const auto thread = [](bool folder, u32 parent, const std::u16string& name) {
        std::vector<u8> d(10 + 2 * name.size(), 0);
        hfsp_put(d, 0, folder ? 3 : 4, 2);
        hfsp_put(d, 4, parent, 4);
        hfsp_put(d, 8, name.size(), 2);
        for (usize i = 0; i < name.size(); ++i) {
            hfsp_put(d, 10 + 2 * i, name[i], 2);
        }
        return d;
    };
    // The root folder: its thread (key 2, "") and its record (key 1, label).
    records.emplace_back(hfsp_key(2, u""), thread(true, 1, o.label));
    std::vector<u8> root(88, 0);
    hfsp_put(root, 0, 1, 2);
    hfsp_put(root, 8, 2, 4);
    hfsp_put(root, 16, kDate, 4);
    records.emplace_back(hfsp_key(1, o.label), root);
    u32 files = 0;
    u32 folders = 0;
    u32 next_id = 16;
    for (const auto& e : entries) {
        next_id = std::max(next_id, e.id + 1);
        std::vector<u8> d(e.folder ? 88 : 248, 0);
        hfsp_put(d, 0, e.folder ? 1 : 2, 2);
        hfsp_put(d, 8, e.id, 4);
        hfsp_put(d, 12, kDate, 4);
        hfsp_put(d, 16, kDate, 4);
        d[41] = e.owner_flags;
        hfsp_put(d, 42, e.mode, 2);
        hfsp_put(d, 44, e.special, 4);
        hfsp_put(d, 56, e.finder_flags, 2);
        if (e.folder) {
            ++folders;
        } else {
            ++files;
            for (usize i = 0; i < 4; ++i) {
                d[48 + i] = static_cast<u8>(i < e.type.size() ? e.type[i] : ' ');
                d[52 + i] = static_cast<u8>(i < e.creator.size() ? e.creator[i] : ' ');
            }
            put_fork(d, 88, e.data.size(), store(e.data, e.fragmented, e.id, 0x00));
            put_fork(d, 168, e.resource.size(), store(e.resource, false, e.id, 0xFF));
        }
        records.emplace_back(hfsp_key(e.parent, e.name), d);
        records.emplace_back(hfsp_key(e.id, u""), thread(e.folder, e.parent, e.name));
    }
    // The valence of each folder: the items in it.
    std::map<u32, u32> valence;
    for (const auto& e : entries) {
        ++valence[e.parent];
    }
    for (auto& [key, data] : records) {
        if (hfsp_get16(data.data()) == 1) {
            hfsp_put(data, 4, valence[hfsp_get32(&data[8])], 4);
        }
    }
    // Keys in the order of the parent ID, then of the names (case-insensitive for HFS+, binary for HFSX).
    std::sort(records.begin(), records.end(),
              [&o](const auto& a, const auto& b) { return hfsp_name_less(a.first, b.first, o.hfsx); });
    std::sort(overflow.begin(), overflow.end(), [](const auto& a, const auto& b) {
        return std::tuple{a.first[4], a.first[5], a.first[6],  a.first[7], a.first[2],
                          a.first[8], a.first[9], a.first[10], a.first[11]} <
               std::tuple{b.first[4], b.first[5], b.first[6],  b.first[7], b.first[2],
                          b.first[8], b.first[9], b.first[10], b.first[11]};
    });

    auto catalog = hfsp_tree(o.node_size, records, true, 516);
    hfsp_header_node(catalog, o.node_size, 516, o.hfsx ? 0xBC : 0xCF, 0x6);
    auto extents = hfsp_tree(512, overflow, false, 10);
    hfsp_header_node(extents, 512, 10, 0, 0x2);
    /// Writes the nodes of a tree into new blocks and gives their run.
    const auto put_tree = [&](const HfsPlusTree& t, u32 node_size) {
        const u32 per = node_size / kBlock;
        const u32 at = take(static_cast<u32>(t.nodes.size()) * per);
        for (usize i = 0; i < t.nodes.size(); ++i) {
            std::copy(t.nodes[i].begin(), t.nodes[i].end(),
                      image.begin() + static_cast<long>(usize{at} * kBlock + i * node_size));
        }
        return std::vector<std::pair<u32, u32>>{{at, static_cast<u32>(t.nodes.size()) * per}};
    };
    const auto extents_runs = put_tree(extents, 512);
    const auto catalog_runs = put_tree(catalog, o.node_size);
    // The allocation file, then two free blocks and the two blocks of the backup volume header and the end.
    const u32 alloc_blocks = (next + 8 + 4) / (kBlock * 8) + 1;
    const u32 alloc_at = take(alloc_blocks);
    take(4);
    const u32 total = next;
    std::vector<u8> bitmap(usize{alloc_blocks} * kBlock, 0);
    /// Marks a block as used.
    const auto mark = [&bitmap](u32 b) { bitmap[b / 8] = static_cast<u8>(bitmap[b / 8] | (0x80U >> (b % 8))); };
    u32 used = 0;
    for (u32 b = 0; b < total - 4; ++b) {
        // Blocks 3 to 7 (after the first 1536 bytes) and the gaps of fragmented files are free.
        if ((b >= 3 && b < 8) || std::find(gaps.begin(), gaps.end(), b) != gaps.end()) {
            continue;
        }
        mark(b);
        ++used;
    }
    mark(total - 2);
    mark(total - 1);
    used += 2;
    std::copy(bitmap.begin(), bitmap.end(), image.begin() + static_cast<long>(usize{alloc_at} * kBlock));

    std::vector<u8> h(512, 0);
    hfsp_put(h, 0, o.hfsx ? 0x4858 : 0x482B, 2);
    hfsp_put(h, 2, o.hfsx ? 5 : 4, 2);
    hfsp_put(h, 4, o.journaled ? (u32{1} << 13) | (u32{1} << 8) : (u32{1} << 8), 4);
    hfsp_put(h, 16, kDate, 4);
    hfsp_put(h, 20, kDate, 4);
    hfsp_put(h, 32, files, 4);
    hfsp_put(h, 36, folders, 4);
    hfsp_put(h, 40, kBlock, 4);
    hfsp_put(h, 44, total, 4);
    hfsp_put(h, 48, total - used, 4);
    hfsp_put(h, 56, 65536, 4);  // The default clump sizes of resource and data forks.
    hfsp_put(h, 60, 65536, 4);
    hfsp_put(h, 64, next_id, 4);
    hfsp_put(h, 72, 1, 8);  // The encodings bitmap: Mac Roman.
    put_fork(h, 192, u64{extents.nodes.size()} * 512, extents_runs);
    put_fork(h, 272, u64{catalog.nodes.size()} * o.node_size, catalog_runs);
    put_fork(h, 112, bitmap.size(), {{alloc_at, alloc_blocks}});
    std::copy(h.begin(), h.end(), image.begin() + 1024);
    std::copy(h.begin(), h.end(), image.begin() + static_cast<long>(usize{total} * kBlock - 1024));
    return image;
}

/// Adds files to the root folder of a new HFS+ volume of mkfs.hfsplus (its catalog is one leaf node): a file record
/// and a thread record for each, the data in two extents with a free block between them, from the end of the volume
/// back. The allocation file, the folder valence and the counts of the volume header change too. It gives false when
/// the catalog has more than one level or the records do not fit in its leaf node.
inline bool add_hfsplus_files(std::vector<u8>& img, const std::vector<std::vector<u8>>& files) {
    const usize vh = 1024;
    const bool binary = hfsp_get16(&img[vh]) == 0x4858;
    const u32 bs = hfsp_get32(&img[vh + 40]);
    const u32 total = hfsp_get32(&img[vh + 44]);
    const usize alloc = usize{hfsp_get32(&img[vh + 112 + 16])} * bs;
    const usize cat = usize{hfsp_get32(&img[vh + 112 + 160 + 16])} * bs;
    const usize ns = hfsp_get16(&img[cat + 32]);
    if (hfsp_get16(&img[cat + 14]) != 1) {
        return false;
    }
    const usize node = cat + hfsp_get32(&img[cat + 24]) * ns;
    std::vector<std::pair<std::vector<u8>, std::vector<u8>>> recs;
    const usize count = hfsp_get16(&img[node + 10]);
    for (usize r = 0; r < count; ++r) {
        const usize at = node + hfsp_get16(&img[node + ns - 2 * (r + 1)]);
        const usize next = node + hfsp_get16(&img[node + ns - 2 * (r + 2)]);
        const usize data = at + 2 + hfsp_get16(&img[at]);
        recs.emplace_back(std::vector<u8>(img.begin() + static_cast<std::ptrdiff_t>(at),
                                          img.begin() + static_cast<std::ptrdiff_t>(data)),
                          std::vector<u8>(img.begin() + static_cast<std::ptrdiff_t>(data),
                                          img.begin() + static_cast<std::ptrdiff_t>(next)));
    }
    u32 id = hfsp_get32(&img[vh + 64]);
    u64 cursor = total - 2;
    u64 used = 0;
    for (usize i = 0; i < files.size(); ++i) {
        const auto& bytes = files[i];
        const u64 blocks = (bytes.size() + bs - 1) / bs;
        const u64 half = blocks / 2;
        const u64 start = cursor - blocks - 1;
        cursor = start - 1;
        std::vector<u8> rec(248, 0);
        hfsp_put(rec, 0, 2, 2);
        hfsp_put(rec, 2, 2, 2);
        hfsp_put(rec, 8, id, 4);
        hfsp_put(rec, 32 + 10, 0100644, 2);
        hfsp_put(rec, 88, bytes.size(), 8);
        hfsp_put(rec, 88 + 12, blocks, 4);
        if (half == 0) {
            // fsck_hfs ends a fork at an empty extent, so a file of one block has one extent.
            hfsp_put(rec, 88 + 16, start + 1, 4);
            hfsp_put(rec, 88 + 20, blocks, 4);
        } else {
            hfsp_put(rec, 88 + 16, start, 4);
            hfsp_put(rec, 88 + 20, half, 4);
            hfsp_put(rec, 88 + 24, start + half + 1, 4);
            hfsp_put(rec, 88 + 28, blocks - half, 4);
        }
        const std::u16string name = u"f" + std::u16string(1, static_cast<char16_t>(u'0' + i));
        std::vector<u8> thread(10 + 2 * name.size(), 0);
        hfsp_put(thread, 0, 4, 2);
        hfsp_put(thread, 4, 2, 4);
        hfsp_put(thread, 8, name.size(), 2);
        for (usize k = 0; k < name.size(); ++k) {
            hfsp_put(thread, 10 + 2 * k, name[k], 2);
        }
        recs.emplace_back(hfsp_key(2, name), rec);
        recs.emplace_back(hfsp_key(id, u""), thread);
        for (u64 b = 0; b < blocks; ++b) {
            const u64 at = b < half ? start + b : start + 1 + b;
            const usize bit = alloc + static_cast<usize>(at / 8);
            img[bit] = static_cast<u8>(img[bit] | (0x80U >> (at % 8)));
            const usize from = static_cast<usize>(b * bs);
            const usize n = std::min<usize>(bs, bytes.size() - from);
            std::copy_n(bytes.begin() + static_cast<std::ptrdiff_t>(from), n,
                        img.begin() + static_cast<std::ptrdiff_t>(at * bs));
        }
        used += blocks;
        ++id;
    }
    std::sort(recs.begin(), recs.end(),
              [&](const auto& a, const auto& b) { return hfsp_name_less(a.first, b.first, binary); });
    std::fill(img.begin() + static_cast<std::ptrdiff_t>(node + 14),
              img.begin() + static_cast<std::ptrdiff_t>(node + ns), u8{0});
    usize at = 14;
    for (usize r = 0; r < recs.size(); ++r) {
        hfsp_put(img, node + ns - 2 * (r + 1), at, 2);
        for (const auto* part : {&recs[r].first, &recs[r].second}) {
            std::copy(part->begin(), part->end(), img.begin() + static_cast<std::ptrdiff_t>(node + at));
            at += part->size();
        }
        if (recs[r].first == hfsp_key(1, u"untitled")) {
            hfsp_put(img, node + at - recs[r].second.size() + 4, hfsp_get32(&recs[r].second[4]) + files.size(), 4);
        }
    }
    if (at + 2 * (recs.size() + 1) >= ns) {
        return false;
    }
    hfsp_put(img, node + ns - 2 * (recs.size() + 1), at, 2);
    hfsp_put(img, node + 10, recs.size(), 2);
    hfsp_put(img, cat + 14 + 6, recs.size(), 4);
    hfsp_put(img, vh + 32, hfsp_get32(&img[vh + 32]) + files.size(), 4);
    hfsp_put(img, vh + 48, hfsp_get32(&img[vh + 48]) - used, 4);
    hfsp_put(img, vh + 64, id, 4);
    std::copy_n(img.begin() + static_cast<std::ptrdiff_t>(vh), 512, img.end() - 1024);
    return true;
}

}  // namespace dc::fs::test
