// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/analysis/tempo.hpp>

#include <deckcast/base/types.hpp>

#include <gtest/gtest.h>

#include <cmath>
#include <span>
#include <vector>

#include "drums.hpp"

using dc::f32;
using dc::f64;
using dc::usize;

namespace {

using dc::analysis::BeatGrid;
using dc::analysis::fit_grid;
using dc::analysis::TempoAnalyzer;
using dc::analysis::TempoOptions;
using dc::analysis::test::DrumPattern;
using dc::analysis::test::drums;

/// Analyses a drum pattern in blocks of 4096 frames.
std::optional<dc::analysis::TempoEstimate> analyse(const DrumPattern& p, const TempoOptions& options = {}) {
    const auto audio = drums(p);
    TempoAnalyzer analyzer(p.sample_rate, 2, options);
    const std::span<const f32> all(audio);
    for (usize at = 0; at < all.size(); at += 8192) {
        analyzer.add(all.subspan(at, std::min<usize>(8192, all.size() - at)));
    }
    return analyzer.finish();
}

/// Gives the distance of a time from the nearest grid beat, in seconds.
f64 phase_error(const BeatGrid& grid, f64 time_s) {
    return std::fabs(time_s - grid.nearest_beat_s(time_s));
}

/// The tempo and the first beat of common dance tempos.
TEST(Tempo, FindsTempoAndFirstBeat) {
    for (const f64 bpm : {90.0, 120.0, 128.0, 140.0, 174.0}) {
        DrumPattern p;
        p.bpm = bpm;
        p.first_beat_s = 0.31;
        const auto t = analyse(p);
        ASSERT_TRUE(t.has_value()) << bpm;
        EXPECT_NEAR(t->grid.bpm, bpm, 0.01) << bpm;
        EXPECT_LT(phase_error(t->grid, p.first_beat_s), 0.012) << bpm << " first beat " << t->grid.first_beat_s;
        EXPECT_GT(t->confidence, 0.2) << bpm;
        EXPECT_GT(t->beats.size(), static_cast<usize>(p.seconds * bpm / 60.0) - 4) << bpm;
    }
}

/// A tempo that is not a whole number keeps its fraction, and a plain kick pattern also works.
TEST(Tempo, FractionalTempoAndPlainKick) {
    DrumPattern p;
    p.bpm = 127.5;
    p.offbeat_hats = false;
    p.snare = false;
    p.sample_rate = 48000.0;
    const auto t = analyse(p);
    ASSERT_TRUE(t.has_value());
    EXPECT_NEAR(t->grid.bpm, 127.5, 0.01);
    EXPECT_LT(phase_error(t->grid, 0.0), 0.012);
}

/// The range moves the result to the octave that the caller wants.
TEST(Tempo, RangeChoosesTheOctave) {
    DrumPattern p;
    p.bpm = 90.0;
    TempoOptions fast;
    fast.min_bpm = 120.0;
    fast.max_bpm = 240.0;
    const auto t = analyse(p, fast);
    ASSERT_TRUE(t.has_value());
    EXPECT_NEAR(t->grid.bpm, 180.0, 0.01);

    TempoOptions narrow;  // Less than one octave: made one octave.
    narrow.min_bpm = 100.0;
    narrow.max_bpm = 110.0;
    const auto u = analyse(p, narrow);
    ASSERT_TRUE(u.has_value());
    EXPECT_NEAR(u->grid.bpm, 180.0, 0.01);
}

/// Silence and short audio give no tempo.
TEST(Tempo, NoTempoForSilenceOrShortAudio) {
    TempoAnalyzer silent(44100.0, 2);
    const std::vector<f32> zeros(44100 * 2 * 10, 0.0F);
    silent.add(zeros);
    EXPECT_FALSE(silent.finish().has_value());

    DrumPattern p;
    p.seconds = 2.0;
    EXPECT_FALSE(analyse(p).has_value());
}

/// finish() starts again, so one analyser can analyse two tracks.
TEST(Tempo, FinishStartsAgain) {
    DrumPattern a;
    a.bpm = 124.0;
    DrumPattern b;
    b.bpm = 100.0;
    TempoAnalyzer analyzer(44100.0, 2);
    analyzer.add(drums(a));
    const auto first = analyzer.finish();
    analyzer.add(drums(b));
    const auto second = analyzer.finish();
    ASSERT_TRUE(first.has_value());
    ASSERT_TRUE(second.has_value());
    EXPECT_NEAR(first->grid.bpm, 124.0, 0.01);
    EXPECT_NEAR(second->grid.bpm, 100.0, 0.01);
}

/// fit_grid() gives each beat its index, so a missing beat does not change the tempo.
TEST(Tempo, FitGrid) {
    const std::vector<f64> beats{1.0, 1.5, 2.0, 3.0, 3.5};  // The beat at 2.5 s is missing.
    const auto grid = fit_grid(beats, 0.5);
    ASSERT_TRUE(grid.has_value());
    EXPECT_NEAR(grid->bpm, 120.0, 1e-9);
    EXPECT_NEAR(grid->first_beat_s, 0.0, 1e-9);

    const std::vector<f64> slow{0.7, 1.2003, 1.7006, 2.2009};  // 119.928 BPM: not snapped.
    const auto exact = fit_grid(slow, 0.5);
    ASSERT_TRUE(exact.has_value());
    EXPECT_NEAR(exact->bpm, 60.0 / 0.5003, 1e-6);
    EXPECT_NEAR(exact->first_beat_s, 0.7 - 0.5003, 1e-6);

    const std::vector<f64> near_whole{0.25, 0.75001, 1.25002};  // 119.998 BPM: snapped to 120.
    EXPECT_DOUBLE_EQ(fit_grid(near_whole, 0.5)->bpm, 120.0);
    EXPECT_NEAR(fit_grid(near_whole, 0.5, false)->bpm, 60.0 / 0.50001, 1e-6);

    EXPECT_FALSE(fit_grid(std::vector<f64>{1.0}, 0.5).has_value());
    EXPECT_FALSE(fit_grid(beats, 0.0).has_value());
}

/// The grid helpers give beat times and positions.
TEST(Tempo, GridHelpers) {
    const BeatGrid grid{120.0, 0.25};
    EXPECT_DOUBLE_EQ(grid.beat_length_s(), 0.5);
    EXPECT_DOUBLE_EQ(grid.beat_time_s(4), 2.25);
    EXPECT_DOUBLE_EQ(grid.beat_time_s(-1), -0.25);
    EXPECT_DOUBLE_EQ(grid.beat_at(1.25), 2.0);
    EXPECT_DOUBLE_EQ(grid.nearest_beat_s(1.4), 1.25);
    EXPECT_DOUBLE_EQ(BeatGrid{}.beat_length_s(), 0.0);
}

}  // namespace
