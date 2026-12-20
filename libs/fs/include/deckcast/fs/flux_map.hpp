// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The sector map of a flux read: where each sector is on each track side, and how well it was read.
///
/// A flux image (KryoFlux, SCP) keeps the flux of each track side, so a reader can find the position of each sector
/// on the rotation of the disk. The map keeps, for each track side, the angle of each sector from the index pulse,
/// the reads of the sector over all revolutions, and its state: good, bad data CRC, bad ID CRC or not found. It also
/// keeps a histogram of the flux intervals of each side, as flux tools show it: the peaks of a good MFM track are at
/// 2, 3 and 4 cells. A user interface draws the map as a disk surface: one ring for each cylinder, one disk for each
/// head.

#include <deckcast/base/types.hpp>
#include <deckcast/fs/amiga_track.hpp>
#include <deckcast/fs/flux.hpp>
#include <deckcast/fs/hfe.hpp>

#include <array>
#include <span>
#include <vector>

namespace dc::fs {

/// The state of one sector of a track side.
enum class FluxSectorState : u8 {
    good,        ///< At least one read gave a good ID and good data.
    bad_data,    ///< The ID was good, but no read gave good data.
    bad_header,  ///< A sector ID was found with a bad CRC. Its number is not certain.
    missing,     ///< The sector is in the range of the disk, but no read found its ID.
};

/// Gives the text of a state: "good", "bad data CRC", "bad ID CRC" or "not found".
[[nodiscard]] const char* to_string(FluxSectorState state) noexcept;

/// One sector on a track side.
struct FluxSectorSpot {
    u32 sector{0};                                  ///< The sector number of the ID.
    u32 cylinder{0};                                ///< The cylinder of the ID (it can differ from the track).
    f32 angle{0};                                   ///< The start, from the index pulse: 0 to 1 is one rotation.
    f32 span{0};                                    ///< The part of the rotation that the sector uses, 0 to 1.
    FluxSectorState state{FluxSectorState::missing};  ///< How well the sector was read.
    bool deleted{false};                            ///< The data has the deleted data mark.
    bool placed{false};  ///< True when the angle comes from the flux; false when it is an estimate (missing).
    u16 reads{0};        ///< The times that the decoder found the sector over all revolutions.
    u16 good_reads{0};   ///< The reads with good data.
};

/// The bins of the flux histogram of a side.
inline constexpr usize kFluxHistogramBins = 128;
/// The width of one bin of the flux histogram, in microseconds: bin k counts the intervals nearest to k × 0.1 µs,
/// so the histogram shows 0 to 12.7 µs.
inline constexpr f32 kFluxHistogramBinUs = 0.1f;

/// The histogram of the flux intervals of a track side.
using FluxHistogram = std::array<u32, kFluxHistogramBins>;

/// The map of one track side.
struct FluxSideMap {
    u32 cylinder{0};                     ///< The cylinder of the drive that read the side.
    u32 head{0};                         ///< The head.
    f32 rpm{0};                          ///< The rotation speed from the index pulses, or 0 without two pulses.
    u32 revolutions{0};                  ///< The full revolutions of the flux.
    bool unformatted{false};             ///< True when the side has no sector IDs at all (for example a skipped track).
    std::vector<FluxSectorSpot> sectors;  ///< The sectors, in the order of their angles.
    FluxHistogram histogram{};           ///< The flux intervals, by length (kFluxHistogramBinUs for each bin).
};

/// The map of all track sides of a flux read.
struct FluxMap {
    bool amiga{false};             ///< True for Amiga MFM tracks, false for ISO/IBM MFM tracks.
    f32 cell_us{0};                ///< The width of a bit cell that the reader found: 2, 1 or 0.5 µs.
    u32 first_sector{1};           ///< The lowest sector number of the disk.
    u32 sectors_per_side{0};       ///< The sectors of a track side.
    std::vector<FluxSideMap> sides;  ///< The sides, in the order of the image (cylinder, then head).

    /// Counts the sectors of all sides in a state.
    [[nodiscard]] usize count(FluxSectorState state) const noexcept;
    /// Tells if the map has no sides.
    [[nodiscard]] bool empty() const noexcept { return sides.empty(); }
};

/// Adds the flux intervals of a track to a histogram. An interval longer than the last bin goes in the last bin.
void add_flux_histogram(const FluxTrack& track, std::span<u32, kFluxHistogramBins> bins) noexcept;

/// Gives the rotation speed of a track from the time between its first two index pulses, or 0 when it has fewer
/// than two pulses.
[[nodiscard]] f32 flux_rpm(const FluxTrack& track) noexcept;

/// Gives the cells of one rotation of a track for a cell width: from the index pulses, else from 300 rpm.
[[nodiscard]] f64 rotation_cells(const FluxTrack& track, f64 cell_us) noexcept;

/// The facts that the side map needs besides the sectors.
struct FluxSideFacts {
    u32 cylinder{0};       ///< The cylinder of the drive.
    u32 head{0};           ///< The head.
    f64 cell_us{2.0};      ///< The cell width of the decode.
    u32 first_sector{1};   ///< The lowest sector number of the disk.
    u32 last_sector{9};    ///< The highest sector number of the disk.
};

/// Makes the map of an ISO/IBM MFM track side from its flux and the sectors that decode_mfm_track() found in the
/// cells of flux_to_cells(track, cell_us, 0). Each sector number gets one spot; a sector of the range that the
/// decoder did not find gets a spot with an estimated angle.
[[nodiscard]] FluxSideMap map_mfm_side(const FluxTrack& track, const FluxSideFacts& facts,
                                       std::span<const HfeSector> sectors);

/// Makes the map of an Amiga MFM track side, as map_mfm_side() does for ISO/IBM tracks.
[[nodiscard]] FluxSideMap map_amiga_side(const FluxTrack& track, const FluxSideFacts& facts,
                                         std::span<const AmigaSector> sectors);

}  // namespace dc::fs
