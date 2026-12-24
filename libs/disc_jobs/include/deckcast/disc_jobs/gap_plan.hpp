// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The gap modes of a rip, and the plan that tells which sectors go into the file of each track.

#include <deckcast/cd/toc.hpp>

#include <deckcast/base/types.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace dc::disc_jobs {

/// What a rip does with the pregap (index 0) of each track after track 1.
enum class GapMode {
    append_to_previous,  ///< The pregap is at the end of the file of the previous track. The default.
    leave_out,           ///< The pregap is in no file. The CUE sheet gives it as PREGAP (silence).
    append_to_next,      ///< The pregap is at the start of the file of its own track.
};

/// Gives the English name of a gap mode, for the log and the settings.
[[nodiscard]] const char* to_string(GapMode mode) noexcept;

/// Reads a gap mode from its name. Gives nothing for an unknown name.
[[nodiscard]] std::optional<GapMode> parse_gap_mode(std::string_view name) noexcept;

/// The sectors of the file of one track.
struct TrackFile {
    usize toc_index{0};  ///< The index of the track in Toc::tracks.
    int number{0};       ///< The track number.
    s32 first{0};        ///< The first sector of the file.
    s32 end{0};          ///< The sector after the last sector of the file.
    s32 index1{0};       ///< The sector of index 1 (the TOC start of the track).
    s32 pregap{0};       ///< The pregap of the track, in sectors.

    /// Gives the number of sectors of the file.
    [[nodiscard]] s32 sectors() const noexcept { return end - first; }
};

/// Makes the file plan of the audio tracks of a disc. pregaps has one value for each audio track
/// (in the order of Toc::audio_tracks()), the sectors of index 0 before index 1. The pregap of the
/// first audio track is not used: audio before it (a hidden track) is in no file. A missing or
/// wrong pregap counts as 0. The files are in track order and do not overlap.
[[nodiscard]] std::vector<TrackFile> plan_track_files(const cd::Toc& toc, std::span<const s32> pregaps, GapMode mode);

}  // namespace dc::disc_jobs
