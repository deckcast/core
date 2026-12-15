// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Flux timings of floppy tracks, and the conversions between flux, MFM bit cells and sectors.
///
/// - The flux stream of a Greaseweazle board (decode_gw_flux() and encode_gw_flux()). The stream is a run of bytes
///   that ends with 0. A byte from 1 to 249 is one flux interval of that many ticks. A byte from 250 to 254 starts a
///   two-byte interval: 250 + (byte - 250) × 255 + next byte - 1. The byte 255 starts an opcode: 1 is an index pulse
///   and 2 is a space (no flux) of a 28-bit count; 3 (write only) asks for a no-flux area. A 28-bit count is four
///   bytes, each with bit 0 set and 7 bits of the count above it, low bits first. The layout comes from the public
///   domain host tools of Greaseweazle (greaseweazle/usb.py, Keir Fraser).
/// - A phase-locked loop that turns flux intervals into bit cells (flux_to_cells()), and the opposite
///   (cells_to_flux()). The cells are packed with the least significant bit first, as decode_mfm_track() of hfe.hpp
///   reads them.
/// - An ISO/IBM MFM track encoder (encode_mfm_track()), from the IBM System/34 double-density layout that the data
///   sheets of PC floppy controllers (for example the µPD765 and the 82077AA) give: gap 4a, the index mark, gap 1,
///   then for each sector the ID field (A1h A1h A1h FEh C H R N CRC), gap 2, the data field (A1h A1h A1h FBh data
///   CRC) and gap 3, and gap 4b to the end of the track. A1h is written with a missing clock bit (4489h).

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>

#include <span>
#include <vector>

namespace dc::fs {

/// The flux of one floppy track side.
struct FluxTrack {
    u32 sample_freq{0};      ///< The ticks of one second.
    std::vector<u32> flux;   ///< The intervals between flux transitions, in ticks, from the start of the read.
    std::vector<u32> index;  ///< The intervals between index pulses, in ticks: the first from the start of the read.
};

/// Decodes a flux stream of a Greaseweazle board. It fails with parse for a stream that does not end with 0, a bad
/// opcode or a stream that ends in the middle of a value.
[[nodiscard]] Result<FluxTrack> decode_gw_flux(std::span<const u8> stream, u32 sample_freq);

/// Encodes flux intervals as a Greaseweazle write stream, with the 0 at the end. An interval longer than 150 µs
/// becomes a space and a no-flux area; a dummy interval of 100 µs is added at the end, because the board stops the
/// write when it loads the last interval.
[[nodiscard]] std::vector<u8> encode_gw_flux(std::span<const u32> flux, u32 sample_freq);

/// Bit cells of a track, packed with the least significant bit first.
struct CellTrack {
    std::vector<u8> bits;  ///< The packed cells.
    usize count{0};        ///< The number of cells.
};

/// Turns flux intervals into bit cells of the nominal width (2 µs for double density, 1 µs for high density) with a
/// phase-locked loop that follows the speed of the drive within ±10 %. Each interval gives zero cells and then a one
/// cell. It converts the intervals from the first index pulse for the given revolutions (all intervals when the
/// track has no index pulse).
[[nodiscard]] CellTrack flux_to_cells(const FluxTrack& track, double cell_us, u32 revolutions = 1);

/// Turns bit cells into flux intervals in ticks: each one cell ends an interval.
[[nodiscard]] std::vector<u32> cells_to_flux(const CellTrack& cells, double cell_us, u32 sample_freq);

/// The layout of an ISO/IBM MFM track.
struct MfmTrackLayout {
    u32 cylinder{0};        ///< The cylinder of the sector IDs.
    u32 head{0};            ///< The head of the sector IDs.
    u32 first_sector{1};    ///< The number of the first sector.
    u32 sector_bytes{512};  ///< The bytes of a sector: 128 << N.
    u32 gap3{84};           ///< The bytes of gap 3 (4Eh) after each data field.
    usize cells{100000};    ///< The cells of the whole track: 100000 for 250 kbit/s at 300 rpm, 200000 for 500 kbit/s.
};

/// Encodes the sectors of a track (each sector_bytes long, in the order of their numbers) as MFM cells. It fails
/// with invalid_argument when the sectors do not fit the track or a sector has the wrong size.
[[nodiscard]] Result<CellTrack> encode_mfm_track(const MfmTrackLayout& layout,
                                                 const std::vector<std::vector<u8>>& sectors);

}  // namespace dc::fs
