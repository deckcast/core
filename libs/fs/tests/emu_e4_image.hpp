// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A small writer of E-mu E4 volumes for the tests and benchmarks: block 0, the folder table, the file table, the
/// cluster map and the clusters, laid out as fs::open_emu_e4() reads them. A file can have its clusters in any order.

#include <deckcast/base/types.hpp>

#include <algorithm>
#include <string>
#include <vector>

namespace dc::fs::test {

/// One file of a test volume.
struct E4TestFile {
    std::string name;           ///< The name (at most 16 characters).
    std::string type{"E4B0"};   ///< The type (4 characters).
    std::vector<u8> data;       ///< The bytes.
    std::vector<u32> clusters;  ///< The clusters of the file in order, or empty for the next free ones.
};

/// One folder of a test volume.
struct E4TestFolder {
    std::string name;               ///< The name.
    std::vector<E4TestFile> files;  ///< The files (at most 16).
};

/// Puts a 16-bit little-endian value.
inline void e4_put16(std::vector<u8>& b, usize at, u32 v) {
    b[at] = static_cast<u8>(v);
    b[at + 1] = static_cast<u8>(v >> 8);
}

/// Puts a 32-bit little-endian value.
inline void e4_put32(std::vector<u8>& b, usize at, u32 v) {
    for (usize i = 0; i < 4; ++i) {
        b[at + i] = static_cast<u8>(v >> (8 * i));
    }
}

/// Writes a volume with clusters of blocks_per_cluster blocks. The tables are at blocks 1 to 10 and the data starts at
/// block 12 (not on a 2048-byte boundary, as on the CD-ROMs).
inline std::vector<u8> build_emu_e4(const std::vector<E4TestFolder>& folders, u32 blocks_per_cluster = 4,
                                    u32 clusters = 64) {
    constexpr u32 kFolderStart = 3;
    constexpr u32 kFolderBlocks = 2;
    constexpr u32 kFileStart = 5;
    constexpr u32 kFileBlocks = 6;
    constexpr u32 kMapStart = 1;
    constexpr u32 kMapBlocks = 2;
    constexpr u32 kFirstData = 14;
    const usize cluster_bytes = usize{blocks_per_cluster} * 512;
    std::vector<u8> img((kFirstData + usize{clusters} * blocks_per_cluster) * 512, 0);
    std::copy_n("EMU3", 4, img.begin());
    e4_put32(img, 4, static_cast<u32>(img.size() / 512));
    e4_put32(img, 8, kFolderStart);
    e4_put32(img, 12, kFolderBlocks);
    e4_put32(img, 16, kFileStart);
    e4_put32(img, 20, kFileBlocks);
    e4_put32(img, 24, kMapStart);
    e4_put32(img, 28, kMapBlocks);
    e4_put32(img, 32, kFirstData);
    e4_put32(img, 36, clusters);
    e4_put32(img, 44, blocks_per_cluster);
    e4_put16(img, kMapStart * 512, 0x8000);
    u32 next_free = 1;
    for (usize f = 0; f < folders.size(); ++f) {
        const usize fe = kFolderStart * 512 + f * 32;
        for (usize i = 0; i < 16; ++i) {
            img[fe + i] = static_cast<u8>(i < folders[f].name.size() ? folders[f].name[i] : ' ');
        }
        img[fe + 17] = static_cast<u8>(0x80U >> (f % 8));
        for (usize k = 0; k < 7; ++k) {
            e4_put16(img, fe + 18 + 2 * k, 0xFFFF);
        }
        const u32 list_block = kFileStart + static_cast<u32>(f);
        e4_put16(img, fe + 18, list_block);
        for (usize i = 0; i < folders[f].files.size(); ++i) {
            const auto& file = folders[f].files[i];
            std::vector<u32> chain = file.clusters;
            const usize count = std::max<usize>(1, (file.data.size() + cluster_bytes - 1) / cluster_bytes);
            while (chain.size() < count) {
                chain.push_back(next_free++);
            }
            for (usize k = 0; k < chain.size(); ++k) {
                e4_put16(img, kMapStart * 512 + chain[k] * 2, k + 1 < chain.size() ? chain[k + 1] : 0x7FFF);
                const usize at = (kFirstData + usize{chain[k] - 1} * blocks_per_cluster) * 512;
                const usize from = k * cluster_bytes;
                const usize n = std::min(cluster_bytes, file.data.size() > from ? file.data.size() - from : 0);
                std::copy_n(file.data.begin() + static_cast<std::ptrdiff_t>(from), n,
                            img.begin() + static_cast<std::ptrdiff_t>(at));
            }
            const usize last = file.data.size() - (chain.size() - 1) * cluster_bytes;
            const usize p = list_block * 512 + i * 32;
            for (usize k = 0; k < 16; ++k) {
                img[p + k] = static_cast<u8>(k < file.name.size() ? file.name[k] : 0);
            }
            img[p + 17] = static_cast<u8>(i);
            e4_put16(img, p + 18, chain.front());
            e4_put16(img, p + 20, static_cast<u32>(chain.size()));
            e4_put16(img, p + 22, static_cast<u32>((last + 511) / 512));
            e4_put16(img, p + 24, static_cast<u32>(last - ((last + 511) / 512 - 1) * 512));
            img[p + 26] = 0x81;
            std::copy_n(file.type.begin(), 4, img.begin() + static_cast<std::ptrdiff_t>(p + 28));
        }
    }
    return img;
}

}  // namespace dc::fs::test
