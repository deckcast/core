// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Reads the bytes of a file along its cluster chain. The FAT and exFAT readers use it.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/fat_chain.hpp>

#include <algorithm>
#include <span>

namespace dc::fs::detail {

/// Reads out.size() bytes at offset of a file whose chain starts at the cluster first. It starts from
/// the cursor when the cursor is in the same file at or before the offset, and moves the cursor.
/// next(cluster) gives the next cluster of the chain, or an error when the chain ends there.
/// place(cluster) gives the byte offset of a cluster in the source.
template <class Next, class Place>
[[nodiscard]] Result<void> read_chain(BlockSource& source, ChainCursor& cursor, u32 first, u64 cluster_bytes,
                                      u64 offset, std::span<u8> out, Next next, Place place) {
    const u64 index = offset / cluster_bytes;
    u32 cluster = first;
    u64 at = 0;
    if (cursor.first == first && cursor.index <= index) {
        cluster = cursor.cluster;
        at = cursor.index;
    }
    for (; at < index; ++at) {
        auto n = next(cluster);
        if (!n.ok()) {
            return n.error();
        }
        cluster = n.value();
    }
    u64 done = 0;
    u64 inside = offset % cluster_bytes;
    while (done < out.size()) {
        const u64 n = std::min<u64>(out.size() - done, cluster_bytes - inside);
        if (auto r = source.read_bytes(place(cluster) + inside,
                                       out.subspan(static_cast<usize>(done), static_cast<usize>(n)));
            !r.ok()) {
            return r.error();
        }
        done += n;
        inside = 0;
        cursor = ChainCursor{first, at, cluster};
        if (done < out.size()) {
            auto following = next(cluster);
            if (!following.ok()) {
                return following.error();
            }
            cluster = following.value();
            ++at;
        }
    }
    return {};
}

}  // namespace dc::fs::detail
