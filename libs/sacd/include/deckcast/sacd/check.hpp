// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The rules check of an SACD album project (Dub milestone 8, step 5). The rules come from the verifier of the
/// dub-re-psa reference design (MECHANICS.md, "Verifier"): the album, the genres and the dates, the discs, the areas
/// and their audio files, the tracks, the index points, the text and its sizes, the ISRCs, and the match of the
/// stereo and the multi-channel areas. Dub adds rules for its clips: a clip must have a length, its fades must fit in
/// it and it must fit in its file.

#include <deckcast/base/types.hpp>
#include <deckcast/sacd/project.hpp>

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace dc::sacd {

/// How bad a problem is.
enum class Severity {
    warning,  ///< The disc can be made, but something is not as expected.
    error,    ///< The disc cannot be made.
};

/// One problem of a project.
struct Issue {
    Severity severity{Severity::error};  ///< How bad it is.
    u64 disc{0};                         ///< The id of the disc, or 0 for the album.
    u64 item{0};                         ///< The id of the track or the clip, or 0.
    std::string message;                 ///< The problem for people, for example "Track 3 is shorter than 1 s".
    /// Compares all fields.
    friend bool operator==(const Issue&, const Issue&) = default;
};

/// What a probe of an audio file found.
struct AudioProbe {
    bool dsd{true};      ///< True for DSD (DSF or DSDIFF), false for PCM.
    bool dst{false};     ///< True for DST frames (a DSDIFF file).
    u32 channels{2};     ///< The number of channels.
    u32 sample_rate{0};  ///< The rate in samples each second.
    u64 frames{0};       ///< The length of the file in SACD frames (rounded down).
};

/// Opens an audio file and tells what it holds, or gives no value when the file cannot be opened.
using AudioProbeFn = std::function<std::optional<AudioProbe>(const std::string& file)>;

/// The checks to do (the options of the verifier).
struct CheckOptions {
    std::optional<u64> disc;  ///< Check only the disc with this id. No value: all discs.
    bool general{true};       ///< The album, the discs, the genres, the dates and the track numbers.
    bool times{true};         ///< The times of the areas, the clips, the tracks and the index points.
    bool text{true};          ///< The text and the ISRCs.
    bool files{true};         ///< The audio files (with probe).
    bool sync{true};          ///< The match of the stereo and the multi-channel area of each disc.
    AudioProbeFn probe;       ///< Opens the audio files. Without it, the file check only looks for the files.
};

/// The rate of DSD on an SACD: DSD64, 2,822,400 samples each second.
inline constexpr u32 kSacdDsdRate = 2'822'400;
/// The most bytes of master text (album and disc text) in one channel.
inline constexpr usize kMaxMasterTextBytes = 1984;
/// The most bytes of area text in all channels.
inline constexpr usize kMaxAreaTextBytes = 1840;
/// The most sectors of 2048 bytes of track text of an area in one channel (estimated in the reference design).
inline constexpr usize kMaxTrackTextSectors = 30;

/// Checks a project. The issues come in the order of the project: the album, then each disc with its areas, clips
/// and tracks. An empty list means that the project has no known problem.
[[nodiscard]] std::vector<Issue> check_project(const Project& project, const CheckOptions& options = {});

/// Tells if a list of issues has an error.
[[nodiscard]] bool has_errors(const std::vector<Issue>& issues) noexcept;

/// Tells if an ISRC is correct: 2 upper-case letters (the country), 3 of 0-9 and A-Z (the owner), 2 digits (the
/// year) and 5 digits (the designation).
[[nodiscard]] bool is_valid_isrc(std::string_view isrc) noexcept;

/// Gives the bytes of a text in a character set, or no value when a character is not in the set. ASCII and Latin
/// use one byte for each character; the Asian sets use two bytes for each character that is not ASCII (estimated:
/// the check does not have the code tables of these sets).
[[nodiscard]] std::optional<usize> encoded_size(std::string_view utf8, CharacterSet charset) noexcept;

}  // namespace dc::sacd
