// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Parts that the FAT and exFAT readers share: the cache of the FAT sectors that were read, and the
/// place of the last read in a cluster chain.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/block_source.hpp>

#include <unordered_map>
#include <vector>

namespace dc::fs::detail {

/// Keeps the FAT sectors that were read, so that a walk along a cluster chain reads each sector once.
/// When the cache has its maximum of sectors, it starts again empty.
class FatSectorCache {
public:
    /// Gives the byte at offset in a FAT that starts at base in the source. The pointer stays valid
    /// until the next call. The bytes up to the end of the sector of offset follow it.
    [[nodiscard]] Result<const u8*> find(BlockSource& source, u64 base, u64 offset, u32 sector_bytes);

private:
    std::unordered_map<u64, std::vector<u8>> sectors_;  ///< The sectors that were read, by sector index.
};

/// The place of the last read of a file in its cluster chain. A read after it in the same file starts
/// from it, so that a file that is read in order does not walk its chain from the start each time.
struct ChainCursor {
    u32 first{0};    ///< The first cluster of the file of the last read.
    u64 index{0};    ///< The index of the cluster in its chain.
    u32 cluster{0};  ///< The cluster.
};

}  // namespace dc::fs::detail
