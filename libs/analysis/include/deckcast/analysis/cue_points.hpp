// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Suggested cue points: the start and the end of the audio, the mix-in and mix-out points, the
/// fade-out of a track that fades, and the start of each section (intro end, vocals, breakdown,
/// drop, outro) as hot cues. Air uses the start, mix and fade points for automatic mixes. Floor
/// shows the hot cues on the pads and the mix points on the waveform.

#include <deckcast/analysis/structure.hpp>
#include <deckcast/analysis/vocals.hpp>
#include <deckcast/analysis/waveform.hpp>

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

namespace dc::analysis {

/// The kind of a suggested cue point.
enum class SuggestedCueKind : std::uint8_t {
    start,      ///< The audio starts: the first time above the start level. Air cues the track here.
    mix_in,     ///< The first downbeat at or after the start. A mix starts the new track here.
    intro_end,  ///< The first section after a quieter intro.
    vocal_in,   ///< The bar where the vocals start.
    breakdown,  ///< The kick drum and the bass stop.
    drop,       ///< The kick drum and the bass come back.
    section,    ///< Another change of section.
    outro,      ///< The last, quieter section starts.
    mix_out,    ///< A mix to the next track starts here: the outro, or some bars before the end of the beats.
    fade_out,   ///< The track fades out from here. Air starts the next track here. Only for tracks that fade.
    end,        ///< The audio ends: the last time above the end level.
};

/// Gives the English name of a cue kind, for example "Mix in". Use it as the cue name.
[[nodiscard]] std::string_view cue_kind_name(SuggestedCueKind kind) noexcept;

/// A suggested cue point.
struct SuggestedCue {
    SuggestedCueKind kind{SuggestedCueKind::start};  ///< The kind.
    double time_s{0.0};                              ///< The position, in seconds from the start of the audio.
    int hot_cue{-1};                                 ///< The suggested pad, from 0, or -1 for a memory cue.
    double confidence{1.0};                          ///< From 0 to 1: how sure the analysis is.
};

/// The settings of suggest_cues().
struct CueOptions {
    double start_dbfs{-48.0};     ///< The RMS level where the audio starts.
    double end_dbfs{-48.0};       ///< The RMS level where the audio ends.
    double fade_drop_db{10.0};    ///< A fade-out starts where the level stays this much below the normal level.
    double fade_window_s{1.0};    ///< The length of the moving mean for the fade-out search.
    double max_fade_part{0.3};    ///< A fade-out must be in the last part of the track: 0.3 is the last 30 %.
    int mix_out_bars{16};         ///< Without an outro, mix_out is this many bars before the last beat.
    std::size_t hot_cues{8};      ///< The count of pads to fill.
    double vocal_threshold{0.5};  ///< The vocal activity where vocals start.
    double vocal_hold_s{2.0};     ///< The vocals must continue this long to count.
};

/// Gives suggested cue points, in time order.
///
/// structure can be null (for example for speech or a track without a tempo): then the result has
/// only start, fade_out and end. vocals can be null: then the result has no vocal_in. The section
/// cues get the pads in time order, after mix_in on pad 0.
[[nodiscard]] std::vector<SuggestedCue> suggest_cues(const Waveform& waveform, const TrackStructure* structure,
                                                     const VocalActivity* vocals, const CueOptions& options = {});

}  // namespace dc::analysis
