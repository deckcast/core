// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Puts the numbered sectors of a floppy disk in order as a flat image. The readers of images that hold the sectors
/// of each track with their numbers (HFE and IMD) use it.

#include <deckcast/base/types.hpp>

#include <optional>
#include <span>
#include <vector>

namespace dc::fs::detail {

/// One good sector of a track.
struct GridSector {
    u32 cylinder{0};           ///< The physical cylinder.
    u32 head{0};               ///< The physical side: 0 or 1.
    u32 number{0};             ///< The sector number: 0 to 255.
    std::span<const u8> data;  ///< The bytes. They must stay valid during lay_out_sectors().
};

/// The flat image of a disk.
struct SectorGrid {
    u32 heads{0};              ///< The sides that have sectors.
    u32 first_sector{0};       ///< The lowest sector number of side 0.
    u32 sectors_per_track{0};  ///< The sectors on each track side.
    u32 sector_size{0};        ///< The bytes of each sector (the most common size).
    u32 missing{0};            ///< The places without a sector.
    std::vector<u8> image;     ///< The sectors: cylinder by cylinder, side by side, lowest number first.
};

/// Makes the flat image of the sectors. A missing sector gives zeros. When two sectors have the same place, the first
/// one is used. Some disks continue the sector numbers of side 0 on side 1 (for example 1 to 26, then 27 to 52). Then
/// each side starts at its own lowest number. It gives nothing when there is no sector.
[[nodiscard]] std::optional<SectorGrid> lay_out_sectors(std::span<const GridSector> sectors, u32 cylinders);

}  // namespace dc::fs::detail
