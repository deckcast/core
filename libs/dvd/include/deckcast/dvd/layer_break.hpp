// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The layer break of a two-layer DVD-Video disc (DVD-9). On an opposite track path disc, layer 0 holds at least half
/// of the data, and the break must be on the first sector of an ECC block (a multiple of 16 sectors). A player jumps
/// to layer 1 at the break with a short pause, so the break goes on the first sector of a VOBU of a title, at a cell
/// start when it can. title_break_points() reads the places of the VOBUs and the cells of the title VOBS from a VTS
/// IFO file (VTS_C_ADT at 0xE0 and VTS_VOBU_ADMAP at 0xE4 of VTSI_MAT, as the public IFO pages of the DVD-Video
/// information pages give them). choose_layer_break() then chooses the break and the empty sectors to put before the
/// files so that the break is on an ECC block.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>

#include <span>
#include <vector>

namespace dc::dvd {

/// The sectors of an ECC block of a DVD.
inline constexpr u32 kEccSectors = 16;

/// A place where layer 1 can start: the first sector of a VOBU of a title.
struct BreakPoint {
    u64 sector{0};           ///< The sector (from the start of the title VOBS, or from the disc start).
    bool cell_start{false};  ///< The VOBU starts a cell, the best place for the break.
    /// Compares all fields.
    friend bool operator==(const BreakPoint&, const BreakPoint&) = default;
};

/// Gives the first sector of each VOBU of the title VOBS of a VTS IFO file, from the start of the title VOBS, with the
/// VOBUs that start a cell marked. Fails when the file is not a VTS IFO or a table is outside the file.
[[nodiscard]] Result<std::vector<BreakPoint>> title_break_points(std::span<const u8> vts_ifo);

/// Gives the sector of the title VOBS (VTS_TT_VOBS, at 0xC4 of VTSI_MAT) from the start of a VTS IFO file.
[[nodiscard]] Result<u32> title_vobs_sector(std::span<const u8> vts_ifo);

/// The VTS IFO file of one title set on a disc.
struct TitleSetFile {
    u64 sector{0};          ///< The first sector of the file on the disc.
    std::vector<u8> bytes;  ///< The bytes of the file.
};

/// Gives the break points of all the title sets as disc sectors, in the order of the sets. Fails with the errors of
/// title_vobs_sector() and title_break_points().
[[nodiscard]] Result<std::vector<BreakPoint>> disc_break_points(std::span<const TitleSetFile> title_sets);

/// A chosen layer break.
struct LayerBreak {
    u64 layer0_sectors{0};   ///< The sectors on layer 0: the first sector of layer 1. A multiple of 16.
    u32 padding{0};          ///< The empty sectors to put before the first file (0 to 15). All points move by it.
    bool cell_start{false};  ///< The break is at a cell start.
};

/// Chooses the layer break of a disc of total sectors (without padding) from break points with disc sectors. Layer 0
/// gets at least half of the sectors and at most layer0_max, and layer 1 at most layer0_max too. A cell start comes
/// first, then the break nearest to the middle. Fails with ErrorCode::unsupported when no point fits.
[[nodiscard]] Result<LayerBreak> choose_layer_break(std::span<const BreakPoint> points, u64 total_sectors,
                                                    u64 layer0_max);

}  // namespace dc::dvd
