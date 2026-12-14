// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A small SquashFS 4.0 writer for the tests and the benchmarks, from the public "Squashfs Binary Format" description:
/// folders, files with data blocks, tail ends in one fragment block, sparse blocks, and symbolic links. Data blocks are
/// LZ4 (with the LZ4 codec of dc_fs) or stored. Metadata blocks are stored. It is not a SquashFS writer of dc_fs: it
/// writes only what the reader needs.

#include "../src/codecs.hpp"

#include <deckcast/base/types.hpp>

#include <algorithm>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace dc::fs::test {

/// A file, folder or symbolic link of a test image. Folders are listed by their paths; a file in "a/b" needs an entry
/// for "a" and for "a/b".
struct SquashItem {
    std::string path;       ///< The path, with "/" between the parts.
    int kind{0};            ///< 0 a file, 1 a folder, 2 a symbolic link.
    std::vector<u8> data;   ///< The data of a file, or the target of a link.
    u32 mtime{1700000000};  ///< The modification time (seconds since 1970).
    bool tail{true};        ///< Put the tail end of the file in the fragment block.
};

/// Appends a little-endian value of n bytes.
inline void sq_put(std::vector<u8>& out, u64 value, usize n) {
    for (usize i = 0; i < n; ++i) {
        out.push_back(static_cast<u8>(value >> (8 * i)));
    }
}

/// Writes a value of n bytes at a position.
inline void sq_set(std::vector<u8>& out, usize at, u64 value, usize n) {
    for (usize i = 0; i < n; ++i) {
        out[at + i] = static_cast<u8>(value >> (8 * i));
    }
}

/// Splits a metadata stream into stored metadata blocks of 8 KiB.
inline std::vector<u8> sq_meta_blocks(const std::vector<u8>& stream) {
    std::vector<u8> out;
    for (usize at = 0; at < stream.size(); at += 8192) {
        const usize n = std::min<usize>(8192, stream.size() - at);
        sq_put(out, 0x8000U | n, 2);
        out.insert(out.end(), stream.begin() + static_cast<std::ptrdiff_t>(at),
                   stream.begin() + static_cast<std::ptrdiff_t>(at + n));
    }
    return out;
}

/// Gives the reference of a position in a metadata stream of stored 8 KiB blocks: the block offset (from the table
/// start) shifted up 16 bits, and the offset in the block.
inline u64 sq_ref(usize pos) {
    return (u64{pos / 8192 * 8194} << 16) | (pos % 8192);
}

/// Writes a SquashFS image with LZ4 as the compressor.
inline std::vector<u8> make_squashfs(const std::vector<SquashItem>& items, u32 block_size = 4096) {
    std::vector<u8> out(96, 0);
    std::vector<std::vector<u8>> fragments;
    struct Node {
        const SquashItem* item{nullptr};
        std::vector<std::string> children;
        u64 ref{0};
        u32 number{0};
        u64 start{0};
        std::vector<u32> sizes;
        u32 frag_index{0xFFFFFFFF};
        u32 frag_offset{0};
    };
    std::map<std::string, Node> nodes;
    nodes[""] = {};
    for (const SquashItem& item : items) {
        nodes[item.path].item = &item;
        const auto slash = item.path.rfind('/');
        const std::string parent = slash == std::string::npos ? "" : item.path.substr(0, slash);
        nodes[parent].children.push_back(item.path);
    }
    // Data blocks of the files, and their tail ends in the fragment block.
    for (auto& [path, node] : nodes) {
        if (node.item == nullptr || node.item->kind != 0) {
            continue;
        }
        const auto& d = node.item->data;
        node.start = out.size();
        const usize full = d.size() / block_size;
        const bool tail = node.item->tail && d.size() % block_size != 0;
        const usize blocks = tail ? full : (d.size() + block_size - 1) / block_size;
        for (usize b = 0; b < blocks; ++b) {
            const usize at = b * block_size;
            const usize n = std::min<usize>(block_size, d.size() - at);
            const std::span<const u8> part(d.data() + at, n);
            if (n == block_size && std::all_of(part.begin(), part.end(), [](u8 x) { return x == 0; })) {
                node.sizes.push_back(0);
                continue;
            }
            const auto packed = detail::lz4_compress(part);
            if (packed.size() < n) {
                out.insert(out.end(), packed.begin(), packed.end());
                node.sizes.push_back(static_cast<u32>(packed.size()));
            } else {
                out.insert(out.end(), part.begin(), part.end());
                node.sizes.push_back(static_cast<u32>(n) | (1U << 24));
            }
        }
        if (tail) {
            // A fragment block holds at most one block of tail ends.
            if (fragments.empty() || fragments.back().size() + d.size() - full * block_size > block_size) {
                fragments.emplace_back();
            }
            node.frag_index = static_cast<u32>(fragments.size() - 1);
            node.frag_offset = static_cast<u32>(fragments.back().size());
            fragments.back().insert(fragments.back().end(), d.begin() + static_cast<std::ptrdiff_t>(full * block_size),
                                    d.end());
        }
    }
    std::vector<u64> fragment_at;
    for (const auto& f : fragments) {
        fragment_at.push_back(out.size());
        out.insert(out.end(), f.begin(), f.end());
    }
    // Inodes: all entries in post order (children before their folder), so that each folder knows its children.
    std::vector<u8> inodes;
    std::vector<u8> listing;
    u32 next_number = 1;
    std::vector<std::string> order;
    std::vector<std::pair<std::string, bool>> stack{{"", false}};
    while (!stack.empty()) {
        auto [path, done] = stack.back();
        stack.pop_back();
        if (done) {
            order.push_back(path);
            continue;
        }
        stack.emplace_back(path, true);
        auto& children = nodes[path].children;
        std::sort(children.begin(), children.end());
        for (const auto& c : children) {
            stack.emplace_back(c, false);
        }
    }
    for (const std::string& path : order) {
        Node& node = nodes[path];
        node.number = next_number++;
        node.ref = sq_ref(inodes.size());
        const int kind = node.item == nullptr ? 1 : node.item->kind;
        const u32 mtime = node.item == nullptr ? 1700000000U : node.item->mtime;
        const u16 type = kind == 0 ? 2 : kind == 1 ? 1 : 3;
        sq_put(inodes, type, 2);
        sq_put(inodes, kind == 1 ? 0755 : 0644, 2);
        sq_put(inodes, 0, 4);
        sq_put(inodes, mtime, 4);
        sq_put(inodes, node.number, 4);
        if (kind == 0) {
            sq_put(inodes, node.start, 4);
            sq_put(inodes, node.frag_index, 4);
            sq_put(inodes, node.frag_offset, 4);
            sq_put(inodes, node.item->data.size(), 4);
            for (const u32 s : node.sizes) {
                sq_put(inodes, s, 4);
            }
        } else if (kind == 2) {
            sq_put(inodes, 1, 4);
            sq_put(inodes, node.item->data.size(), 4);
            inodes.insert(inodes.end(), node.item->data.begin(), node.item->data.end());
        } else {
            // The listing: one header for each run of at most 256 entries in the same inode block.
            const usize list_start = listing.size();
            usize i = 0;
            while (i < node.children.size()) {
                const u64 block = nodes[node.children[i]].ref >> 16;
                usize n = 0;
                while (i + n < node.children.size() && n < 256 && (nodes[node.children[i + n]].ref >> 16) == block) {
                    ++n;
                }
                const u32 base = nodes[node.children[i]].number;
                sq_put(listing, n - 1, 4);
                sq_put(listing, block, 4);
                sq_put(listing, base, 4);
                for (usize k = 0; k < n; ++k) {
                    const Node& c = nodes[node.children[i + k]];
                    const std::string name = node.children[i + k].substr(node.children[i + k].rfind('/') + 1);
                    sq_put(listing, c.ref & 0xFFFF, 2);
                    sq_put(listing, static_cast<u16>(static_cast<s32>(c.number) - static_cast<s32>(base)), 2);
                    sq_put(listing, c.item->kind == 0 ? 2 : c.item->kind == 1 ? 1 : 3, 2);
                    sq_put(listing, name.size() - 1, 2);
                    listing.insert(listing.end(), name.begin(), name.end());
                }
                i += n;
            }
            const u64 list_ref = sq_ref(list_start);
            sq_put(inodes, list_ref >> 16, 4);
            sq_put(inodes, node.children.size() + 2, 4);
            sq_put(inodes, node.children.empty() ? 3 : listing.size() - list_start + 3, 2);
            sq_put(inodes, list_ref & 0xFFFF, 2);
            sq_put(inodes, 0, 4);
        }
    }
    const u64 inode_table = out.size();
    const auto inode_blocks = sq_meta_blocks(inodes);
    out.insert(out.end(), inode_blocks.begin(), inode_blocks.end());
    const u64 dir_table = out.size();
    const auto dir_blocks = sq_meta_blocks(listing);
    out.insert(out.end(), dir_blocks.begin(), dir_blocks.end());
    // The fragment table: one entry for each fragment block (stored), at most 512 in a metadata block.
    std::vector<u8> frag_entries;
    for (usize i = 0; i < fragments.size(); ++i) {
        sq_put(frag_entries, fragment_at[i], 8);
        sq_put(frag_entries, static_cast<u32>(fragments[i].size()) | (1U << 24), 4);
        sq_put(frag_entries, 0, 4);
    }
    const u64 frag_meta = out.size();
    const auto frag_blocks = sq_meta_blocks(frag_entries);
    out.insert(out.end(), frag_blocks.begin(), frag_blocks.end());
    const u64 frag_table = out.size();
    for (usize b = 0; b * 512 < fragments.size(); ++b) {
        sq_put(out, frag_meta + b * 8194, 8);
    }
    // The ID table: one ID (0).
    const u64 id_meta = out.size();
    const auto id_blocks = sq_meta_blocks(std::vector<u8>(4, 0));
    out.insert(out.end(), id_blocks.begin(), id_blocks.end());
    const u64 id_table = out.size();
    sq_put(out, id_meta, 8);
    u16 log = 0;
    while ((u32{1} << log) < block_size) {
        ++log;
    }
    sq_set(out, 0, 0x73717368, 4);
    sq_set(out, 4, next_number - 1, 4);
    sq_set(out, 8, 1700000000, 4);
    sq_set(out, 12, block_size, 4);
    sq_set(out, 16, fragments.size(), 4);
    sq_set(out, 20, 5, 2);
    sq_set(out, 22, log, 2);
    sq_set(out, 24, 0x0001 | 0x0008, 2);
    sq_set(out, 26, 1, 2);
    sq_set(out, 28, 4, 2);
    sq_set(out, 30, 0, 2);
    sq_set(out, 32, nodes[""].ref, 8);
    sq_set(out, 40, out.size(), 8);
    sq_set(out, 48, id_table, 8);
    sq_set(out, 56, ~u64{0}, 8);
    sq_set(out, 64, inode_table, 8);
    sq_set(out, 72, dir_table, 8);
    sq_set(out, 80, fragments.empty() ? ~u64{0} : frag_table, 8);
    sq_set(out, 88, ~u64{0}, 8);
    out.resize((out.size() + 4095) / 4096 * 4096);
    return out;
}

}  // namespace dc::fs::test
