// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Read the DJ data that Serato DJ keeps in the tags of audio files: hot cues, saved loops, the track
/// colour, the beat grid and the beat grid lock. The format is from the public serato-tags notes
/// (https://github.com/Holzhaus/serato-tags).
///
/// These functions are not for the audio thread: they allocate and do file I/O.

#include <deckcast/base/result.hpp>

#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace dc::tags {

/// A hot cue of Serato.
struct SeratoCue {
    std::uint8_t index{0};         ///< The hot cue pad, from 0.
    std::uint32_t position_ms{0};  ///< The position in milliseconds from the start of the track.
    std::uint32_t color{0};        ///< The colour as 0xRRGGBB.
    std::string name;              ///< The name. Usually empty.

    /// Compares all the fields.
    friend bool operator==(const SeratoCue&, const SeratoCue&) = default;
};

/// A saved loop of Serato.
struct SeratoLoop {
    std::uint8_t index{0};      ///< The loop slot, from 0.
    std::uint32_t start_ms{0};  ///< The start in milliseconds from the start of the track.
    std::uint32_t end_ms{0};    ///< The end in milliseconds from the start of the track.
    std::uint32_t color{0};     ///< The colour as 0xRRGGBB.
    bool locked{false};         ///< The loop is locked.
    std::string name;           ///< The name. Usually empty.

    /// Compares all the fields.
    friend bool operator==(const SeratoLoop&, const SeratoLoop&) = default;
};

/// A marker of a Serato beat grid. Each marker is on a beat. The last marker gives the tempo from
/// there to the end. Each other marker gives the number of beats to the next marker.
struct SeratoGridMarker {
    float position_s{0.0F};          ///< The position in seconds from the start of the track.
    float bpm{0.0F};                 ///< The tempo after the last marker. 0 for the other markers.
    std::uint32_t beats_to_next{0};  ///< The beats to the next marker. 0 for the last marker.

    /// Compares all the fields.
    friend bool operator==(const SeratoGridMarker&, const SeratoGridMarker&) = default;
};

/// The Serato DJ data of one track.
struct SeratoData {
    std::vector<SeratoCue> cues;               ///< The hot cues, in the order of the tag.
    std::vector<SeratoLoop> loops;             ///< The saved loops, in the order of the tag.
    std::optional<std::uint32_t> track_color;  ///< The colour of the track as 0xRRGGBB, as in the tag.
    bool beat_grid_locked{false};              ///< The beat grid is locked.
    std::vector<SeratoGridMarker> beat_grid;   ///< The beat grid. Empty when the track has none.
    bool has_markers{false};                   ///< The file has the markers tag (cues, loops, colour).

    /// Compares all the fields.
    friend bool operator==(const SeratoData&, const SeratoData&) = default;
};

/// Reads the content of a "Serato Markers2" tag (the ID3v2 GEOB object) into data: cues, loops,
/// the track colour and the beat grid lock. Entries of other kinds, for example Flip, are skipped.
/// Gives parse for content that is not in the format.
[[nodiscard]] Result<void> decode_serato_markers2(std::span<const std::uint8_t> content, SeratoData& data);

/// Gives the content of a "Serato Markers2" tag for the cues, loops, track colour and lock of data.
/// decode_serato_markers2() reads it back.
[[nodiscard]] std::vector<std::uint8_t> encode_serato_markers2(const SeratoData& data);

/// Reads the content of a "Serato BeatGrid" tag. Gives parse for content that is not in the format.
[[nodiscard]] Result<std::vector<SeratoGridMarker>> decode_serato_beatgrid(std::span<const std::uint8_t> content);

/// Gives the content of a "Serato BeatGrid" tag for the markers. decode_serato_beatgrid() reads it
/// back.
[[nodiscard]] std::vector<std::uint8_t> encode_serato_beatgrid(const std::vector<SeratoGridMarker>& markers);

/// Gives the tempo between a marker and the next one: the BPM of the last marker, or the beats to
/// the next marker divided by the time to it. Gives 0 for an index out of range or no time.
[[nodiscard]] double serato_grid_bpm(const std::vector<SeratoGridMarker>& markers, std::size_t index) noexcept;

/// Reads the Serato DJ data of an audio file: GEOB frames in the ID3v2 tag of MP3, WAV and AIFF,
/// Vorbis comments of FLAC, and freeform atoms of MP4 (M4A, ALAC). A file with no Serato data, or of
/// another format (for example Ogg), gives empty data. Gives not_found for a missing file,
/// unsupported for a file that TagLib cannot open, and parse for Serato data that is damaged.
[[nodiscard]] Result<SeratoData> read_serato_data(const std::filesystem::path& file);

}  // namespace dc::tags
