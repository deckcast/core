// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Suggested loops: parts of a track that start on a bar line, have a length in bars and repeat
/// without a click or a change of sound. The suggestions have no vocals, or vocals that a stem
/// separator can remove. Floor shows them as stored loops. Air can use an intro or outro loop to
/// make a track longer in an automatic mix.

#include <deckcast/analysis/structure.hpp>
#include <deckcast/analysis/vocals.hpp>
#include <deckcast/base/types.hpp>

#include <cstddef>
#include <cstdint>
#include <vector>

namespace dc::analysis {

/// What to do with loops that have vocals.
enum class VocalPolicy : u8 {
    avoid,          ///< Suggest only loops without vocals.
    allow_removed,  ///< Also suggest loops with vocals; the player must play them without the vocal stem.
};

/// Where a loop is in the track.
enum class LoopRole : u8 {
    intro,  ///< In the first section. Good to mix the track in.
    body,   ///< In a middle section.
    outro,  ///< In the last section. Good to mix the track out.
};

/// The settings of suggest_loops().
struct LoopOptions {
    int target_bars{4};                      ///< The loop length to find, in bars.
    bool allow_shorter{true};                ///< Also try half, a quarter (and so on) of the target, down to min_bars.
    int min_bars{1};                         ///< The shortest loop, in bars.
    usize max_loops{8};                      ///< The most loops to give.
    f64 min_score{0.6};                      ///< The lowest score (0 to 1) to give.
    VocalPolicy vocals{VocalPolicy::avoid};  ///< What to do with loops that have vocals.
    f64 max_vocal{0.3};                      ///< A loop with a vocal level (see vocal_level()) above this has vocals.
};

/// A suggested loop.
struct SuggestedLoop {
    f64 start_s{0.0};                 ///< The start, on a bar line, in seconds.
    f64 end_s{0.0};                   ///< The end, in seconds.
    s64 first_beat{0};                ///< The first beat in the grid.
    int bars{0};                      ///< The length in bars.
    f64 score{0.0};                   ///< From 0 to 1: how well the loop repeats. Higher is better.
    f32 vocal{0.0F};                  ///< The vocal level in the loop, from 0 to 1. 0 when no vocal data was given.
    bool needs_vocal_removal{false};  ///< The loop has vocals: play it without the vocal stem.
    LoopRole role{LoopRole::body};    ///< Where the loop is.
};

/// Gives suggested loops, in time order.
///
/// A candidate starts on each bar line and has the target length (or a shorter length when
/// allow_shorter is set). It is not used when it crosses the start of a section or is almost
/// silent. Its score compares each beat of the loop with the beat one loop length later (or
/// earlier, at the end of the track): a part that repeats has the same levels. A length that is
/// not the target gets a lower score. With vocals, a loop that has vocals is not used, or is
/// marked needs_vocal_removal with VocalPolicy::allow_removed. Without vocals (a null pointer),
/// the loops are not checked for vocals. The best intro and outro loops come first, then the best
/// of the others; loops do not overlap.
[[nodiscard]] std::vector<SuggestedLoop> suggest_loops(const TrackStructure& structure, const VocalActivity* vocals,
                                                       const LoopOptions& options = {});

}  // namespace dc::analysis
