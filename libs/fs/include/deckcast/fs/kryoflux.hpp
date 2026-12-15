// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#pragma once

/// @file
/// KryoFlux stream files: the flux of one track side, as the KryoFlux board sent it over USB.
///
/// The layout comes from the public "KryoFlux Stream File Documentation" (Jean Louis-Guérin, revision 1.1, 2013),
/// which is based on the stream protocol notes of the Software Preservation Society. A stream is a run of blocks.
/// The first byte of a block tells its kind:
///
/// - 00h to 07h (Flux2): a flux interval of two bytes, (header << 8) + next byte.
/// - 08h, 09h, 0Ah (Nop1, Nop2, Nop3): one, two or three bytes to skip.
/// - 0Bh (Ovl16): add 10000h to the next flux interval.
/// - 0Ch (Flux3): a flux interval of the next two bytes, high byte first.
/// - 0Dh (OOB): an out-of-band block: the type (one byte), the size of the data (two bytes, little-endian) and the
///   data. Type 1 is StreamInfo, 2 is Index, 3 is StreamEnd, 4 is KFInfo (text) and 0Dh is the end of the file.
/// - 0Eh to FFh (Flux1): a flux interval of that many ticks.
///
/// The stream position counts the bytes of all blocks except the out-of-band blocks. An Index block gives the
/// position of the next flux interval after the index pulse and the ticks from the previous transition to the pulse.
/// The sample clock is 24027428.57 Hz and the index clock is an eighth of it, unless a KFInfo block gives "sck=" and
/// "ick=". A dump of a disk is one file for each track side, named trackCC.H.raw (CC is the cylinder of the drive,
/// H the head).

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/flux.hpp>
#include <deckcast/fs/greaseweazle.hpp>

#include <atomic>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace dc::fs {

class BlockSource;

/// The sample clock of the KryoFlux board when the stream does not give one: ((18432000 × 73) / 14) / 4 Hz.
inline constexpr double kKryoFluxSampleClock = 18432000.0 * 73.0 / 14.0 / 4.0;

/// A decoded KryoFlux stream file.
struct KryoFluxStream {
    FluxTrack track;                 ///< The flux intervals and the index pulses, in ticks of the rounded sample clock.
    double sample_clock{0};          ///< The exact ticks of one second of the flux.
    double index_clock{0};           ///< The ticks of one second of the index counter.
    std::string info;                ///< The text of the KFInfo blocks, one line for each block.
    u32 status{0};                   ///< The status of the StreamEnd block: 0 ok, 1 buffer problem, 2 no index pulse.
    std::vector<u32> index_counter;  ///< The value of the index counter at each index pulse.
};

/// Tells if a file name has the form of a KryoFlux track file (trackCC.H.raw, case ignored).
[[nodiscard]] bool is_kryoflux_track_name(const std::filesystem::path& file);

/// Decodes a stream file in memory. It stops at the end-of-file block or at the end of the data. It fails with parse
/// for a truncated block, an unknown out-of-band type, or a stream position that does not agree with the bytes read
/// (lost data).
[[nodiscard]] Result<KryoFluxStream> decode_kryoflux_stream(std::span<const u8> stream);

/// Encodes flux as a stream file: a KFInfo block with the clocks, the flux with an Index block for each index
/// pulse, a StreamInfo block, a StreamEnd block with status 0, and the end-of-file block. Intervals are converted to
/// the KryoFlux sample clock when the track has another one.
[[nodiscard]] std::vector<u8> encode_kryoflux_stream(const FluxTrack& track);

/// Reads the stream files of a dump (the folder of the given track file), finds the density and the sectors of the
/// MFM tracks and gives the sectors as a flat image. The cylinder in each sector ID puts the sectors in place, so a
/// 40-track disk dumped with double steps gives a 40-track image. It fails with not_found when the folder has no
/// track files, and with unsupported when track 0 has no MFM sectors.
[[nodiscard]] Result<FloppyReport> read_kryoflux_dump(const std::filesystem::path& track_file,
                                                      const std::atomic<bool>* cancel = nullptr);

/// Writes the flux of each track side of a disk as trackCC.H.raw files in a folder. tracks holds the sides in the
/// order cylinder 0 head 0, cylinder 0 head 1, and so on. It fails with io when a file cannot be written.
[[nodiscard]] Result<void> write_kryoflux_dump(const std::filesystem::path& folder, u32 heads,
                                               std::span<const FluxTrack> tracks);

/// Encodes the sectors of a disk image as MFM tracks and writes them as a KryoFlux dump in a folder: two revolutions
/// for each track side, with an index pulse at the start of each. It fails with invalid_argument when the image does
/// not have the size of the geometry, and with io when a file cannot be written.
[[nodiscard]] Result<void> save_kryoflux_image(const std::filesystem::path& folder, const FloppyTrackGeometry& geometry,
                                               std::span<const u8> image);

/// Reads a KryoFlux dump into memory as a block source of its sectors.
[[nodiscard]] Result<std::unique_ptr<BlockSource>> open_kryoflux_source(const std::filesystem::path& track_file);

}  // namespace dc::fs
