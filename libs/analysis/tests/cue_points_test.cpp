// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/analysis/cue_points.hpp>

#include <deckcast/base/types.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <optional>

#include "song_util.hpp"

using dc::f32;
using dc::f64;

namespace {

using dc::analysis::cue_kind_name;
using dc::analysis::CueOptions;
using dc::analysis::suggest_cues;
using dc::analysis::SuggestedCue;
using dc::analysis::SuggestedCueKind;
using dc::analysis::Waveform;
using dc::analysis::test::standard_analysis;
using dc::analysis::test::standard_song;

/// Gives the first cue of a kind, or no value.
std::optional<SuggestedCue> find(const std::vector<SuggestedCue>& cues, SuggestedCueKind kind) {
    const auto it = std::find_if(cues.begin(), cues.end(), [&](const SuggestedCue& c) { return c.kind == kind; });
    if (it == cues.end()) {
        return std::nullopt;
    }
    return *it;
}

/// The standard song gets a cue at each section, on the pads in time order.
TEST(CuePoints, StandardSong) {
    const auto song = standard_song();
    const auto& cues = standard_analysis().cues;
    ASSERT_FALSE(cues.empty());
    EXPECT_TRUE(std::is_sorted(cues.begin(), cues.end(),
                               [](const SuggestedCue& a, const SuggestedCue& b) { return a.time_s < b.time_s; }));

    const auto start = find(cues, SuggestedCueKind::start);
    ASSERT_TRUE(start.has_value());
    EXPECT_NEAR(start->time_s, song.first_beat_s, 0.02);
    EXPECT_EQ(start->hot_cue, -1);

    const auto mix_in = find(cues, SuggestedCueKind::mix_in);
    ASSERT_TRUE(mix_in.has_value());
    EXPECT_NEAR(mix_in->time_s, song.bar_s(0), 0.02);
    EXPECT_EQ(mix_in->hot_cue, 0);

    const struct {
        SuggestedCueKind kind;
        int bar;
    } expected[] = {{SuggestedCueKind::intro_end, 16}, {SuggestedCueKind::vocal_in, 20},
                    {SuggestedCueKind::breakdown, 32}, {SuggestedCueKind::drop, 40},
                    {SuggestedCueKind::outro, 56},     {SuggestedCueKind::mix_out, 56}};
    int last_pad = 0;
    for (const auto& e : expected) {
        const auto c = find(cues, e.kind);
        ASSERT_TRUE(c.has_value()) << cue_kind_name(e.kind);
        EXPECT_NEAR(c->time_s, song.bar_s(e.bar), 0.02) << cue_kind_name(e.kind);
        if (e.kind != SuggestedCueKind::mix_out) {
            EXPECT_GT(c->hot_cue, last_pad) << cue_kind_name(e.kind);
            last_pad = c->hot_cue;
        } else {
            EXPECT_EQ(c->hot_cue, -1);
        }
    }
    const auto end = find(cues, SuggestedCueKind::end);
    ASSERT_TRUE(end.has_value());
    EXPECT_NEAR(end->time_s, song.bar_s(song.bars()), 0.3);
    // The song ends on full level: no fade-out.
    EXPECT_FALSE(find(cues, SuggestedCueKind::fade_out).has_value());
}

/// Makes waveform data with an RMS level in dBFS for each second.
Waveform level_waveform(const std::vector<f64>& dbfs) {
    Waveform w;
    w.sample_rate = 100.0;
    w.frames_per_bin = 1.0;
    for (const f64 db : dbfs) {
        const auto v = static_cast<f32>(std::pow(10.0, db / 20.0));
        for (int i = 0; i < 100; ++i) {
            w.bins.push_back({-v, v, v, v, v, v});
        }
    }
    w.frames = w.bins.size();
    return w;
}

/// A track that fades out gets a fade-out point, and the start and the end skip the silence.
/// Without a structure there are no beat cues.
TEST(CuePoints, FadeOutWithoutTempo) {
    std::vector<f64> levels(2, -90.0);       // 2 s of silence.
    levels.insert(levels.end(), 60, -14.0);  // 60 s of music.
    for (int i = 1; i <= 12; ++i) {
        levels.push_back(-14.0 - 3.0 * i);  // A fade of 3 dB each second.
    }
    levels.insert(levels.end(), 3, -90.0);
    const auto cues = suggest_cues(level_waveform(levels), nullptr, nullptr);
    ASSERT_EQ(cues.size(), 3U);
    EXPECT_EQ(cues[0].kind, SuggestedCueKind::start);
    EXPECT_NEAR(cues[0].time_s, 2.0, 0.01);
    EXPECT_EQ(cues[1].kind, SuggestedCueKind::fade_out);
    EXPECT_NEAR(cues[1].time_s, 64.0, 1.0);  // -14 - 10 dB is reached after about 3.3 s of the fade.
    EXPECT_EQ(cues[2].kind, SuggestedCueKind::end);
    EXPECT_NEAR(cues[2].time_s, 73.0, 0.01);  // The last second above -48 dBFS is -47 dBFS.

    CueOptions late;
    late.max_fade_part = 0.05;  // The fade must be in the last 5 %: it is not.
    EXPECT_EQ(suggest_cues(level_waveform(levels), nullptr, nullptr, late).size(), 2U);
}

/// Silence and empty data give no cues.
TEST(CuePoints, Silence) {
    EXPECT_TRUE(suggest_cues(level_waveform(std::vector<f64>(10, -90.0)), nullptr, nullptr).empty());
    EXPECT_TRUE(suggest_cues(Waveform{}, nullptr, nullptr).empty());
}

/// Each kind has a name.
TEST(CuePoints, Names) {
    EXPECT_EQ(cue_kind_name(SuggestedCueKind::mix_in), "Mix in");
    EXPECT_EQ(cue_kind_name(SuggestedCueKind::fade_out), "Fade out");
    EXPECT_EQ(cue_kind_name(SuggestedCueKind::vocal_in), "Vocals");
}

}  // namespace
