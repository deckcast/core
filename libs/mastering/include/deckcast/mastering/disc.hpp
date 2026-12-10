// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The export of a mastered album to an audio CD master: the disc layout from the tracks, the
/// 16-bit audio stream, and a DDP fileset with a PQ sheet.

#include <deckcast/base/result.hpp>
#include <deckcast/cd/burn.hpp>
#include <deckcast/dsp/dither.hpp>
#include <deckcast/formats/pcm.hpp>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <span>
#include <string>
#include <vector>

namespace dc::mastering {

/// The frames of one CD sector: 2352 bytes of 16-bit stereo.
inline constexpr std::int64_t frames_per_sector = 588;

/// The sample rate of an audio CD.
inline constexpr std::uint32_t cd_sample_rate = 44100;

/// The data of one track of a disc.
struct DiscTrack {
    std::string title;            ///< The title, for CD-TEXT and the PQ sheet.
    std::string performer;        ///< The performer, for CD-TEXT.
    std::string songwriter;       ///< The songwriter, for CD-TEXT.
    std::string composer;         ///< The composer, for CD-TEXT.
    std::string isrc;             ///< The ISRC: 12 characters (A-Z and 0-9), or empty.
    double pause_s{2.0};          ///< The silence before the track, in seconds. Not used for track 1. 0: gapless.
    std::vector<double> index_s;  ///< Index 2 and up: seconds from the start of the track, increasing.
    bool pre_emphasis{false};     ///< The audio has 50/15 µs pre-emphasis.
    bool copy_permitted{false};   ///< Set the "digital copy permitted" flag.
};

/// The data of a disc.
struct DiscInfo {
    std::string title;              ///< The album title, for CD-TEXT and the PQ sheet.
    std::string performer;          ///< The album performer, for CD-TEXT and the PQ sheet.
    std::string upc;                ///< The catalogue number (UPC/EAN): 13 digits, or empty.
    bool cd_text{true};             ///< Write CD-TEXT when any text is set.
    std::vector<DiscTrack> tracks;  ///< One entry for each track of audio, in order.
};

/// The settings of the audio conversion to 16 bits.
struct DiscAudioOptions {
    bool dither{false};  ///< Dither to 16 bits. Leave it false when master_album() already dithered to 16 bits.
    dsp::NoiseShaping noise_shaping{dsp::NoiseShaping::lipshitz};  ///< The noise shaping of the dither.
    std::uint64_t seed{1};                                         ///< The seed of the dither noise.
};

/// The disc that disc_layout() makes from the tracks.
struct DiscPlan {
    cd::DiscLayout layout;                   ///< The layout: track lengths, pregaps, indexes, ISRCs and CD-TEXT.
    std::vector<std::int64_t> start_frames;  ///< The first frame of the audio of each track in the stream.
    std::vector<std::int64_t> pause_frames;  ///< The silence before each track, in frames.
    std::int64_t frames{0};  ///< The frames of the stream, with the silence at the end to a full sector.
};

/// Makes the layout of a disc from the tracks (44.1 kHz, mono or stereo) and the disc data. The
/// tracks play without a break: each pause is silence between two tracks, and a track with pause 0
/// follows the previous track sample by sample. Index 1 of a track is at the start of the sector that
/// has the first frame of the track, so a track can start up to 587 frames (13 ms) early. The stream
/// ends with silence to a full sector. A layout that breaks a Red Book rule (for example a track
/// shorter than 4 s) gives ErrorCode::invalid_argument.
[[nodiscard]] Result<DiscPlan> disc_layout(std::span<const formats::PcmAudio> tracks, const DiscInfo& info);

/// Gives the audio stream of a plan as a source for cd::write_ddp() or cd::write_disc(): 16-bit
/// little-endian stereo from LBA 0. A mono track gives the same sample on both channels. The source
/// keeps references to the tracks: they must live longer than the source.
[[nodiscard]] cd::BurnSource disc_audio_source(std::span<const formats::PcmAudio> tracks, const DiscPlan& plan,
                                               const DiscAudioOptions& options = {});

/// The settings of export_ddp().
struct DdpExportOptions {
    std::string
        master_id;  ///< The master identifier of the DDP fileset, up to 48 characters. Empty: the UPC or "DECKCAST".
    bool checksums{true};    ///< Write CHECKSUM.MD5 and CHECKSUM.TXT.
    bool pq_sheet{true};     ///< Write PQSHEET.TXT and PQSHEET.CSV next to the fileset.
    DiscAudioOptions audio;  ///< The conversion to 16 bits.
};

/// The file names of the PQ sheets that export_ddp() writes.
inline constexpr std::string_view pq_sheet_text_name = "PQSHEET.TXT";

/// The file name of the PQ sheet as CSV.
inline constexpr std::string_view pq_sheet_csv_name = "PQSHEET.CSV";

/// The result of export_ddp().
struct DdpExportReport {
    DiscPlan plan;            ///< The disc.
    std::int64_t clipped{0};  ///< Samples out of the 16-bit range, which the conversion clipped.
};

/// Writes a mastered album as a DDP 2.00 fileset to a directory, with a PQ sheet. The directory is made
/// when it does not exist, and files with the same names are replaced. The progress gives the part
/// done, from 0 to 1; false stops the write with ErrorCode::conflict.
[[nodiscard]] Result<DdpExportReport> export_ddp(const std::filesystem::path& directory,
                                                 std::span<const formats::PcmAudio> tracks, const DiscInfo& info,
                                                 const DdpExportOptions& options = {},
                                                 const std::function<bool(double)>& progress = {});

}  // namespace dc::mastering
