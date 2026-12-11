// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Track structure: the level of each beat, the bars (the downbeat) and the sections (intro,
/// breakdown, drop, outro and so on) of a track. It uses the waveform data and the beat grid of a
/// track analysis, so it does not decode the audio again. The cue and loop suggestions use it.

#include <deckcast/analysis/tempo.hpp>
#include <deckcast/analysis/waveform.hpp>

#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace dc::analysis {

/// The mean levels of the waveform data in one beat.
struct BeatFeature {
    double start_s{0.0};  ///< The start of the beat, in seconds.
    double end_s{0.0};    ///< The start of the next beat, in seconds.
    float rms{0.0F};      ///< The mean RMS level.
    float low{0.0F};      ///< The mean peak of the low band (the kick drum and the bass).
    float mid{0.0F};      ///< The mean peak of the mid band.
    float high{0.0F};     ///< The mean peak of the high band (hi-hats and cymbals).
};

/// Gives the features of each complete beat of the grid in the waveform, from beat 0 of the grid.
/// Gives an empty list for a grid without a tempo or a waveform without bins.
[[nodiscard]] std::vector<BeatFeature> beat_features(const Waveform& waveform, const BeatGrid& grid);

/// The settings of analyze_structure().
struct StructureOptions {
    int beats_per_bar{4};     ///< The beats in one bar. Most dance music has 4.
    int window_bars{2};       ///< The bars before and after a bar line that the section search compares.
    int min_section_bars{4};  ///< The shortest section, in bars.
    double threshold{0.12};   ///< The smallest change (0 to 1) that starts a new section.
};

/// A part of the track with an almost constant sound.
struct Section {
    std::int64_t first_beat{0};  ///< The first beat of the section, in the grid.
    std::int64_t end_beat{0};    ///< The beat after the section.
    double start_s{0.0};         ///< The start, in seconds.
    double end_s{0.0};           ///< The end, in seconds.
    float energy{0.0F};          ///< The mean RMS level, from 0 to about 1 (1 is the loud parts of the track).
    float low{0.0F};             ///< The mean low band level, from 0 to about 1.
    double change{0.0};          ///< How much the sound changes at the start, from 0 to 1. 0 for the first section.
};

/// The structure of a track.
struct TrackStructure {
    BeatGrid grid;                    ///< The beat grid of the analysis.
    int beats_per_bar{4};             ///< The beats in one bar.
    std::int64_t downbeat{0};         ///< The first beat of the first complete bar (0 to beats_per_bar - 1).
    double downbeat_confidence{0.0};  ///< From 0 to 1: how much better the downbeat is than the other choices.
    std::vector<BeatFeature> beats;   ///< The features of each beat.
    std::vector<float> norm;          ///< The level that scales rms, low, mid and high to about 1.
    std::vector<Section> sections;    ///< The sections, in time order. They start on bar lines.

    /// Gives the grid with beat 0 on the downbeat: see bar_grid().
    [[nodiscard]] BeatGrid downbeat_grid() const noexcept { return BeatGrid{grid.bpm, grid.beat_time_s(downbeat)}; }
};

/// Finds the downbeat and the sections of a track.
///
/// The downbeat is the beat position in the bar where the sound changes most, because sections
/// start on bar lines. A track with no change of sound has a low downbeat_confidence. A section starts where the mean
/// levels of window_bars bars before a bar line are different from the levels of the bars after
/// it. Gives no value when the waveform has fewer than 2 bars of beats.
[[nodiscard]] std::optional<TrackStructure> analyze_structure(const Waveform& waveform, const BeatGrid& grid,
                                                              const StructureOptions& options = {});

}  // namespace dc::analysis
