// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Analyses the synthetic test songs once and keeps the results for all tests.

#include <deckcast/analysis/track.hpp>

#include <deckcast/base/types.hpp>

#include <map>
#include <span>

#include "song.hpp"

namespace dc::analysis::test {

/// Analyses a song with waveform, tempo, vocals and suggestions (no loudness and no key).
inline TrackAnalysis analyse_song(const Song& song, const TrackAnalysisOptions& base = {}) {
    TrackAnalysisOptions options = base;
    options.loudness = false;
    options.key = false;
    const auto audio = render(song);
    auto analyzer = TrackAnalyzer::create(song.sample_rate, 2, options);
    const std::span<const f32> all(audio);
    for (usize at = 0; at < all.size(); at += 8192) {
        analyzer.value().add(all.subspan(at, std::min<usize>(8192, all.size() - at)));
    }
    return analyzer.value().finish();
}

/// Gives the analysis of the standard song with default options. It is made once.
inline const TrackAnalysis& standard_analysis() {
    static const TrackAnalysis result = analyse_song(standard_song());
    return result;
}

}  // namespace dc::analysis::test
