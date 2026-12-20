// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#pragma once

/// @file
/// Internal helpers of the flux image formats (KryoFlux stream files and SCP images): they find the sectors of MFM
/// track sides, and they make the MFM flux of a disk image.

#include <deckcast/base/result.hpp>
#include <deckcast/fs/flux.hpp>
#include <deckcast/fs/greaseweazle.hpp>

#include <atomic>
#include <functional>
#include <span>
#include <vector>

namespace dc::fs::detail {

/// One track side of a flux image.
struct FluxSide {
    u32 head{0};                              ///< The head that read the side.
    std::function<Result<FluxTrack>()> load;  ///< Gives the flux of the side (it can read a file).
    u32 cylinder{0};                          ///< The cylinder of the drive that read the side.
};

/// Finds the density and the sectors on the first side, then puts the good sectors of every side in place. The
/// cylinder in each sector ID puts the sectors in place, so a 40-track disk read with double steps gives a 40-track
/// image. When the first side has no ISO/IBM MFM sectors, it reads the sides as Amiga tracks and gives an ADF image
/// (11 or 22 sectors of 512 bytes on each side). It fails with not_found when there are no sides, with unsupported
/// when the first side has neither kind of sectors and with conflict when cancel becomes true. what names the format
/// in the messages. The report also gets the sector map of each side (FloppyReport::flux).
[[nodiscard]] Result<FloppyReport> read_flux_sides(std::span<const FluxSide> sides, const char* what,
                                                   const std::atomic<bool>* cancel);

/// Encodes the sectors of a disk image as MFM flux of the given clock, in the encoding of the geometry (ISO/IBM or
/// Amiga): revolutions copies of each track side, with an index pulse at the start of each copy. The sides are in the
/// order cylinder 0 head 0, cylinder 0 head 1, and so on. It fails with invalid_argument when the image does not have
/// the size of the geometry.
[[nodiscard]] Result<std::vector<FluxTrack>> mfm_flux_tracks(const FloppyTrackGeometry& geometry,
                                                             std::span<const u8> image, u32 sample_freq,
                                                             u32 revolutions);

}  // namespace dc::fs::detail
