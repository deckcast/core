// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A small HFS image writer for the tests and the benchmarks: folders and files with one extent each, 512-byte
/// allocation blocks, and a catalog of leaf nodes in one chain (no index nodes). It is not an HFS writer of dc_fs: it
/// writes only what the reader needs, from "Inside Macintosh: Files".

#include <deckcast/base/types.hpp>

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

namespace dc::fs::test {

/// A file or a folder of the test image.
struct HfsTestEntry {
    u32 parent{2};         ///< The catalog node ID of the parent folder (2 is the root folder).
    u32 id{16};            ///< The catalog node ID (16 and up).
    std::string name;      ///< The name in Mac Roman.
    bool folder{false};    ///< True for a folder.
    std::vector<u8> data;  ///< The data fork of a file.
};

/// Writes a big-endian 16-bit value into a buffer.
inline void hfs_put16(std::vector<u8>& b, usize at, u32 v) {
    b[at] = static_cast<u8>(v >> 8);
    b[at + 1] = static_cast<u8>(v);
}

/// Writes a big-endian 32-bit value into a buffer.
inline void hfs_put32(std::vector<u8>& b, usize at, u32 v) {
    hfs_put16(b, at, v >> 16);
    hfs_put16(b, at + 2, v & 0xFFFF);
}

/// Makes a catalog record: the key (parent and name, padded to an even length) and the folder or file data.
inline std::vector<u8> hfs_catalog_record(u32 parent, const std::string& name, bool folder, u32 id, u32 size, u16 start,
                                          u16 count) {
    std::vector<u8> r(7 + name.size(), 0);
    r[0] = static_cast<u8>(6 + name.size());
    hfs_put32(r, 2, parent);
    r[6] = static_cast<u8>(name.size());
    std::copy(name.begin(), name.end(), r.begin() + 7);
    if (r.size() % 2 != 0) {
        r.push_back(0);
    }
    std::vector<u8> d(folder ? 70 : 102, 0);
    d[0] = folder ? 1 : 2;
    if (folder) {
        hfs_put32(d, 6, id);
        hfs_put32(d, 14, 3'850'000'000U);
    } else {
        hfs_put32(d, 20, id);
        hfs_put32(d, 26, size);
        hfs_put32(d, 48, 3'850'000'000U);
        hfs_put16(d, 74, start);
        hfs_put16(d, 76, count);
    }
    r.insert(r.end(), d.begin(), d.end());
    return r;
}

/// Builds an HFS image with the label and the entries.
inline std::vector<u8> build_hfs(const std::string& label, const std::vector<HfsTestEntry>& entries) {
    constexpr u32 kBlock = 512;
    constexpr u32 kFirst = 4;  // The first allocation block, in 512-byte sectors.
    // The allocation blocks: 2 for the extents file, then the catalog, then the files.
    u32 next = 2;
    std::vector<std::pair<u32, u32>> where(entries.size());
    for (usize i = 0; i < entries.size(); ++i) {
        where[i] = {0, static_cast<u32>((entries[i].data.size() + kBlock - 1) / kBlock)};
    }
    // Pack the records into leaf nodes of 512 bytes.
    std::vector<std::vector<std::vector<u8>>> leaves(1);
    usize used = 14;
    auto add = [&](std::vector<u8> r) {
        if (used + r.size() + 2 * (leaves.back().size() + 2) > 512) {
            leaves.emplace_back();
            used = 14;
        }
        used += r.size();
        leaves.back().push_back(std::move(r));
    };
    add(hfs_catalog_record(1, label, true, 2, 0, 0, 0));
    // The file blocks follow the catalog, whose size is known only after the pack: pack first, then set the starts.
    for (usize i = 0; i < entries.size(); ++i) {
        add(hfs_catalog_record(entries[i].parent, entries[i].name, entries[i].folder, entries[i].id,
                               static_cast<u32>(entries[i].data.size()), 0, static_cast<u16>(where[i].second)));
    }
    const u32 nodes = static_cast<u32>(leaves.size() + 1);
    next = 2 + nodes;
    for (auto& w : where) {
        w.first = next;
        next += w.second;
    }
    // Write the starts into the file records (the record of entry i is the record i + 1 in pack order).
    usize k = 0;
    for (auto& leaf : leaves) {
        for (auto& r : leaf) {
            if (k > 0 && !entries[k - 1].folder) {
                const usize at = ((usize{r[0]} + 2) & ~usize{1}) + 74;
                hfs_put16(r, at, where[k - 1].first);
            }
            ++k;
        }
    }
    std::vector<u8> img(usize{kFirst} * 512 + usize{next} * kBlock + 1024, 0);
    auto block_at = [](u32 b) { return usize{kFirst} * 512 + usize{b} * kBlock; };
    const usize m = 1024;
    hfs_put16(img, m, 0x4244);
    hfs_put16(img, m + 18, next);
    hfs_put32(img, m + 20, kBlock);
    hfs_put16(img, m + 28, kFirst);
    img[m + 36] = static_cast<u8>(label.size());
    std::copy(label.begin(), label.end(), img.begin() + m + 37);
    hfs_put32(img, m + 130, 1024);
    hfs_put16(img, m + 136, 2);
    hfs_put32(img, m + 146, nodes * 512);
    hfs_put16(img, m + 150, 2);
    hfs_put16(img, m + 152, nodes);
    // The header nodes: the extents file has no leaf; the catalog leaves are nodes 1 to n.
    auto header = [&](u32 block, u32 first_leaf, u32 last_leaf, u32 count) {
        const usize n = block_at(block);
        img[n + 8] = 1;
        hfs_put16(img, n + 10, 3);
        hfs_put32(img, n + 14 + 10, first_leaf);
        hfs_put32(img, n + 14 + 14, last_leaf);
        hfs_put16(img, n + 14 + 18, 512);
        hfs_put32(img, n + 14 + 22, count);
    };
    header(0, 0, 0, 2);
    header(2, 1, static_cast<u32>(leaves.size()), nodes);
    for (usize l = 0; l < leaves.size(); ++l) {
        const usize n = block_at(static_cast<u32>(3 + l));
        hfs_put32(img, n, l + 1 < leaves.size() ? static_cast<u32>(l + 2) : 0);
        img[n + 8] = 0xFF;
        img[n + 9] = 1;
        hfs_put16(img, n + 10, static_cast<u32>(leaves[l].size()));
        usize at = 14;
        for (usize i = 0; i < leaves[l].size(); ++i) {
            hfs_put16(img, n + 512 - 2 * (i + 1), static_cast<u32>(at));
            std::copy(leaves[l][i].begin(), leaves[l][i].end(), img.begin() + static_cast<std::ptrdiff_t>(n + at));
            at += leaves[l][i].size();
        }
        hfs_put16(img, n + 512 - 2 * (leaves[l].size() + 1), static_cast<u32>(at));
    }
    for (usize i = 0; i < entries.size(); ++i) {
        std::copy(entries[i].data.begin(), entries[i].data.end(),
                  img.begin() + static_cast<std::ptrdiff_t>(block_at(where[i].first)));
    }
    return img;
}

}  // namespace dc::fs::test
