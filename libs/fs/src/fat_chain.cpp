// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/fs/fat_chain.hpp>

#include <utility>

namespace dc::fs::detail {

namespace {

/// The most FAT sectors that the cache keeps.
constexpr usize kMaxSectors = 4096;

}  // namespace

/// Reads the sector of the offset when the cache does not have it, then points into it.
Result<const u8*> FatSectorCache::find_sector(BlockSource& source, u64 base, u64 offset, u32 sector_bytes) {
    const u64 sector = offset / sector_bytes;
    auto it = sectors_.find(sector);
    if (it == sectors_.end()) {
        if (sectors_.size() >= kMaxSectors) {
            last_ = nullptr;
            sectors_.clear();
        }
        std::vector<u8> data(sector_bytes);
        if (auto r = source.read_bytes(base + sector * sector_bytes, data); !r.ok()) {
            return r.error();
        }
        it = sectors_.emplace(sector, std::move(data)).first;
    }
    last_sector_ = sector;
    last_ = it->second.data();
    return last_ + static_cast<usize>(offset % sector_bytes);
}

}  // namespace dc::fs::detail
