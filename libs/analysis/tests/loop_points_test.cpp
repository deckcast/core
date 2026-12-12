// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/analysis/loop_points.hpp>

#include <deckcast/base/types.hpp>

#include <gtest/gtest.h>

#include <algorithm>

#include "song_util.hpp"

using dc::f64;
using dc::ssize;
using dc::usize;

namespace {

using dc::analysis::LoopOptions;
using dc::analysis::LoopRole;
using dc::analysis::suggest_loops;
using dc::analysis::SuggestedLoop;
using dc::analysis::VocalActivity;
using dc::analysis::VocalPolicy;
using dc::analysis::test::standard_analysis;
using dc::analysis::test::standard_song;

/// Tells if a loop shares time with the voice of the standard song (bars 20 to 31 and 44 to 55).
bool has_voice(const SuggestedLoop& loop) {
    const auto song = standard_song();
    const auto in = [&](int from, int to) {
        return loop.start_s < song.bar_s(to) - 0.01 && song.bar_s(from) < loop.end_s - 0.01;
    };
    return in(20, 32) || in(44, 56);
}

/// The default loops are 4 bars (or shorter) on bar lines, do not overlap, and have no vocals.
TEST(LoopPoints, DefaultLoopsAvoidVocals) {
    const auto song = standard_song();
    const auto& a = standard_analysis();
    ASSERT_TRUE(a.structure.has_value());
    ASSERT_TRUE(a.vocals.has_value());
    const auto& loops = a.loops;
    ASSERT_GE(loops.size(), 2U);
    bool intro = false;
    bool outro = false;
    for (usize i = 0; i < loops.size(); ++i) {
        const SuggestedLoop& l = loops[i];
        EXPECT_FALSE(has_voice(l)) << l.start_s;
        EXPECT_FALSE(l.needs_vocal_removal);
        EXPECT_LE(l.vocal, 0.3F);
        EXPECT_GE(l.score, 0.6);
        // allow_shorter is on by default: a loop has the target length, or half of it where the
        // target does not fit (for example at the end of a section).
        EXPECT_TRUE(l.bars == 4 || l.bars == 2 || l.bars == 1) << l.start_s;
        // The loop starts on a bar line of the song.
        const f64 bar = (l.start_s - song.first_beat_s) / (4.0 * 60.0 / song.bpm);
        EXPECT_NEAR(bar, std::round(bar), 0.01) << l.start_s;
        EXPECT_NEAR(l.end_s - l.start_s, l.bars * 4 * 60.0 / song.bpm, 0.01);
        if (i > 0) {
            EXPECT_GE(l.start_s, loops[i - 1].end_s - 1e-6);
        }
        intro = intro || l.role == LoopRole::intro;
        outro = outro || l.role == LoopRole::outro;
    }
    EXPECT_TRUE(intro);
    EXPECT_TRUE(outro);
    // Most loops have the target length.
    const auto full = std::count_if(loops.begin(), loops.end(), [](const SuggestedLoop& l) { return l.bars == 4; });
    EXPECT_GE(2 * full, static_cast<ssize>(loops.size()));
}

/// The target length is configurable.
TEST(LoopPoints, TargetBars) {
    const auto& a = standard_analysis();
    for (const int target : {1, 2, 8}) {
        LoopOptions options;
        options.target_bars = target;
        options.allow_shorter = false;
        const auto loops = suggest_loops(*a.structure, &*a.vocals, options);
        ASSERT_FALSE(loops.empty()) << target;
        for (const auto& l : loops) {
            EXPECT_EQ(l.bars, target);
            EXPECT_FALSE(has_voice(l)) << target << " " << l.start_s;
        }
    }
    // 16 bars fit only in the intro and the outro.
    LoopOptions longest;
    longest.target_bars = 16;
    longest.allow_shorter = false;
    longest.min_score = 0.0;
    for (const auto& l : suggest_loops(*a.structure, &*a.vocals, longest)) {
        EXPECT_TRUE(l.role == LoopRole::intro || l.role == LoopRole::outro);
    }
}

/// With allow_removed, loops in the vocal parts are allowed and marked.
TEST(LoopPoints, AllowRemovedVocals) {
    const auto& a = standard_analysis();
    LoopOptions options;
    options.vocals = VocalPolicy::allow_removed;
    options.max_loops = 20;
    const auto loops = suggest_loops(*a.structure, &*a.vocals, options);
    const auto marked =
        std::count_if(loops.begin(), loops.end(), [](const SuggestedLoop& l) { return l.needs_vocal_removal; });
    EXPECT_GT(marked, 0);
    for (const auto& l : loops) {
        if (has_voice(l)) {
            EXPECT_TRUE(l.needs_vocal_removal) << l.start_s;
        }
    }
}

/// A vocal stem activity marks the loops in the same way as the analysis.
TEST(LoopPoints, VocalsFromStem) {
    const auto& a = standard_analysis();
    VocalActivity all;
    all.values_per_second = 10.0;
    all.values.assign(static_cast<usize>(a.duration_s() * 10.0) + 1, 1.0F);
    EXPECT_TRUE(suggest_loops(*a.structure, &all, {}).empty());
    // Without vocal data the loops are not checked.
    EXPECT_FALSE(suggest_loops(*a.structure, nullptr, {}).empty());
}

}  // namespace
