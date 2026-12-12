// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/analysis/structure.hpp>

#include <deckcast/base/types.hpp>

#include <gtest/gtest.h>

#include <cmath>

#include "song_util.hpp"

using dc::f64;
using dc::usize;

namespace {

using dc::analysis::analyze_structure;
using dc::analysis::beat_features;
using dc::analysis::BeatGrid;
using dc::analysis::Waveform;
using dc::analysis::test::standard_analysis;
using dc::analysis::test::standard_song;

/// The beat features cover each complete beat, and a beat with a kick has a high low band.
TEST(Structure, BeatFeatures) {
    Waveform w;
    w.sample_rate = 100.0;
    w.frames_per_bin = 1.0;  // One bin for each 10 ms.
    w.frames = 400;
    w.bins.resize(400);
    for (usize i = 0; i < 400; ++i) {
        w.bins[i].rms = (i % 50) < 10 ? 0.8F : 0.2F;  // Loud for the first 0.1 s of each 0.5 s.
        w.bins[i].low = (i % 50) < 10 ? 1.0F : 0.0F;
    }
    const auto beats = beat_features(w, BeatGrid{120.0, 0.0});
    ASSERT_EQ(beats.size(), 8U);
    EXPECT_DOUBLE_EQ(beats[3].start_s, 1.5);
    EXPECT_DOUBLE_EQ(beats[3].end_s, 2.0);
    EXPECT_NEAR(beats[3].rms, 0.32F, 1e-5);
    EXPECT_NEAR(beats[3].low, 0.2F, 1e-5);
    EXPECT_TRUE(beat_features(w, BeatGrid{}).empty());
    EXPECT_TRUE(beat_features(Waveform{}, BeatGrid{120.0, 0.0}).empty());
}

/// The structure of the standard song: the downbeat and the sections.
TEST(Structure, FindsSections) {
    const auto song = standard_song();
    const auto& a = standard_analysis();
    ASSERT_TRUE(a.tempo.has_value());
    EXPECT_NEAR(a.tempo->grid.bpm, 128.0, 0.01);
    ASSERT_TRUE(a.structure.has_value());
    const auto& s = *a.structure;
    const BeatGrid bars = s.downbeat_grid();
    // The downbeat grid has a bar line on the first beat of the song.
    const f64 bar_s = 4.0 * bars.beat_length_s();
    const f64 offset = std::remainder(bars.first_beat_s - song.first_beat_s, bar_s);
    EXPECT_LT(std::fabs(offset), 0.02) << "downbeat " << s.downbeat;
    EXPECT_GT(s.downbeat_confidence, 0.1);

    // The voice starts a section too (bars 20 and 44).
    ASSERT_EQ(s.sections.size(), 7U);
    const int starts[] = {0, 16, 20, 32, 40, 44, 56};
    for (usize i = 1; i < 7; ++i) {
        EXPECT_NEAR(s.sections[i].start_s, song.bar_s(starts[i]), 0.02) << i;
        EXPECT_GT(s.sections[i].change, 0.1) << i;
    }
    // The breakdown has no kick and no bass.
    EXPECT_LT(s.sections[3].low, 0.4F * s.sections[2].low);
    EXPECT_GT(s.sections[4].low, 0.7F);
}

/// Audio that is too short for two bars has no structure.
TEST(Structure, TooShort) {
    Waveform w;
    w.sample_rate = 100.0;
    w.frames_per_bin = 1.0;
    w.frames = 300;
    w.bins.resize(300, {-0.5F, 0.5F, 0.3F, 0.3F, 0.1F, 0.1F});
    EXPECT_FALSE(analyze_structure(w, BeatGrid{120.0, 0.0}).has_value());
}

}  // namespace
