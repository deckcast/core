// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#pragma once

/// @file
/// The layout that the CP/M reader and the CP/M image maker share (seasip.info: "CP/M 2.2 disc format" and "Sector
/// skewing").

#include <deckcast/base/types.hpp>
#include <deckcast/fs/cpm.hpp>

namespace dc::fs::detail {

/// The bytes of a CP/M record.
inline constexpr u32 kCpmRecord = 128;
/// The bytes of a directory entry.
inline constexpr u32 kCpmEntry = 32;

/// Gives the byte offset in the image of a 128-byte record of the data area (after the reserved tracks), with the
/// software skew of the format.
[[nodiscard]] inline u64 cpm_record_offset(const CpmFormat& f, u64 record) noexcept {
    const u32 per_sector = f.sector_bytes / kCpmRecord;
    const u64 sector_index = record / per_sector;
    const u64 track = f.reserved_tracks + sector_index / f.sectors;
    auto sector = static_cast<u32>(sector_index % f.sectors);
    if (!f.skew.empty() && sector < f.skew.size()) {
        sector = f.skew[sector];
    }
    return (track * f.sectors + sector) * f.sector_bytes + (record % per_sector) * kCpmRecord;
}

/// Gives the blocks that the directory takes at the start of the data area.
[[nodiscard]] inline u32 cpm_directory_blocks(const CpmFormat& f) noexcept {
    return (f.directory_entries * kCpmEntry + f.block_bytes - 1) / f.block_bytes;
}

}  // namespace dc::fs::detail
