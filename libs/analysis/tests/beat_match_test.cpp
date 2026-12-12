// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/analysis/beat_match.hpp>

#include <deckcast/base/types.hpp>

#include <gtest/gtest.h>

#include <cmath>

using dc::f64;

namespace {

using dc::analysis::align_phase;
using dc::analysis::bar_grid;
using dc::analysis::beat_loop;
using dc::analysis::BeatGrid;
using dc::analysis::match_tempo;
using dc::analysis::PhaseLock;
using dc::analysis::PhaseLockOptions;
using dc::analysis::TempoMatchOptions;

/// The rate makes the follower tempo the same as the leader tempo.
TEST(BeatMatch, MatchTempo) {
    const auto m = match_tempo(128.0, 124.0);
    ASSERT_TRUE(m.has_value());
    EXPECT_NEAR(m->rate, 128.0 / 124.0, 1e-12);
    EXPECT_DOUBLE_EQ(m->beat_ratio, 1.0);
    EXPECT_NEAR(m->pitch_percent, 3.2258, 1e-3);
    EXPECT_TRUE(m->in_range);

    const auto slow = match_tempo(128.0, 140.0);
    ASSERT_TRUE(slow.has_value());
    EXPECT_LT(slow->rate, 1.0);
    EXPECT_NEAR(slow->pitch_percent, -8.571, 1e-3);
    EXPECT_FALSE(slow->in_range);

    TempoMatchOptions wide;
    wide.max_pitch_percent = 10.0;
    EXPECT_TRUE(match_tempo(128.0, 140.0, wide)->in_range);

    EXPECT_FALSE(match_tempo(0.0, 120.0).has_value());
    EXPECT_FALSE(match_tempo(120.0, -1.0).has_value());
}

/// Half and double tempo use the beat ratio, not a large rate change.
TEST(BeatMatch, HalfAndDoubleTempo) {
    const auto up = match_tempo(174.0, 87.0);
    ASSERT_TRUE(up.has_value());
    EXPECT_DOUBLE_EQ(up->beat_ratio, 2.0);
    EXPECT_NEAR(up->rate, 1.0, 1e-12);

    const auto down = match_tempo(85.0, 172.0);
    ASSERT_TRUE(down.has_value());
    EXPECT_DOUBLE_EQ(down->beat_ratio, 0.5);
    EXPECT_NEAR(down->rate, 85.0 / 86.0, 1e-12);

    TempoMatchOptions strict;
    strict.allow_half_double = false;
    const auto plain = match_tempo(174.0, 87.0, strict);
    EXPECT_DOUBLE_EQ(plain->beat_ratio, 1.0);
    EXPECT_NEAR(plain->rate, 2.0, 1e-12);
    EXPECT_FALSE(plain->in_range);
}

/// The seek moves the follower beat onto the leader beat, by the shortest way.
TEST(BeatMatch, AlignBeats) {
    const BeatGrid leader{120.0, 0.0};    // Beats each 0.5 s.
    const BeatGrid follower{120.0, 0.1};  // Beats at 0.1, 0.6, ...
    // The leader is on a beat (beat 4). The follower is 0.1 s before its beat 2: it is 0.2 beat late.
    const auto a = align_phase(leader, 2.0, follower, 1.0);
    ASSERT_TRUE(a.has_value());
    EXPECT_NEAR(a->error_beats, 0.2, 1e-9);
    EXPECT_NEAR(a->seek_s, 0.1, 1e-9);
    // After the seek, the error is 0.
    EXPECT_NEAR(align_phase(leader, 2.0, follower, 1.0 + a->seek_s)->error_beats, 0.0, 1e-9);

    // An error of 0.7 beat is shorter as -0.3 beat.
    const auto b = align_phase(leader, 2.35, follower, 1.1);
    EXPECT_NEAR(b->error_beats, -0.3, 1e-9);
    EXPECT_NEAR(b->seek_s, -0.15, 1e-9);

    EXPECT_FALSE(align_phase(BeatGrid{}, 0.0, follower, 0.0).has_value());
    EXPECT_FALSE(align_phase(leader, 0.0, follower, 0.0, 0.0).has_value());
}

/// Bar alignment moves the follower to the same beat of the bar, and the follower tempo can be
/// different.
TEST(BeatMatch, AlignBarsAndRatio) {
    const BeatGrid leader{128.0, 0.0};
    const BeatGrid follower{64.0, 0.25};
    // The leader is at beat 5 (beat 2 of bar 2). The follower is on its beat 0 (a downbeat):
    // one follower beat is two leader beats.
    const f64 t = leader.beat_time_s(5);
    const auto a = align_phase(leader, t, follower, 0.25, 2.0, 4.0);
    ASSERT_TRUE(a.has_value());
    EXPECT_NEAR(a->error_beats, 1.0, 1e-9);
    EXPECT_NEAR(a->seek_s, 0.5 * follower.beat_length_s(), 1e-9);

    // bar_grid() moves beat 0 to a downbeat.
    const BeatGrid g = bar_grid(BeatGrid{120.0, 0.2}, 3);
    EXPECT_DOUBLE_EQ(g.bpm, 120.0);
    EXPECT_NEAR(g.first_beat_s, 1.7, 1e-12);
}

/// An auto loop starts on the nearest beat.
TEST(BeatMatch, BeatLoop) {
    const BeatGrid grid{120.0, 0.1};
    const auto loop = beat_loop(grid, 1.3, 4.0);
    ASSERT_TRUE(loop.has_value());
    EXPECT_NEAR(loop->start_s, 1.1, 1e-12);
    EXPECT_NEAR(loop->end_s, 3.1, 1e-12);
    EXPECT_FALSE(beat_loop(BeatGrid{}, 1.0, 4.0).has_value());
    EXPECT_FALSE(beat_loop(grid, 1.0, 0.0).has_value());
}

/// Simulates two decks: the follower starts with a phase error and a small tempo error. The lock
/// removes the phase error, learns the tempo error, and never changes the rate by more than the
/// limit.
TEST(BeatMatch, PhaseLockConverges) {
    const f64 leader_bpm = 128.0;
    const f64 follower_bpm = 127.8;  // The analysed tempo is 0.2 BPM wrong.
    PhaseLockOptions options;
    PhaseLock lock(options);
    const auto match = match_tempo(leader_bpm, 128.0);  // The rate from the (wrong) analysis.
    lock.set_match(*match);
    f64 leader_beat = 0.0;
    f64 follower_beat = -0.3;
    const f64 block_s = 512.0 / 48000.0;
    f64 max_rate_change = 0.0;
    for (int i = 0; i < 20 * 94; ++i) {  // 20 s.
        const f64 rate = lock.update(leader_beat, follower_beat, 60.0 / leader_bpm, block_s);
        max_rate_change = std::max(max_rate_change, std::fabs(rate - match->rate));
        leader_beat += block_s * leader_bpm / 60.0;
        follower_beat += block_s * follower_bpm / 60.0 * rate;
    }
    EXPECT_LT(std::fabs(lock.error_beats()), 0.01);
    EXPECT_LE(max_rate_change, options.max_nudge + 1e-12);
}

/// The lock does not change the rate in the deadband, and reset() clears what it learned.
TEST(BeatMatch, PhaseLockDeadband) {
    PhaseLock lock;
    const f64 rate = lock.update(10.0, 10.0 - 0.0005, 0.5, 0.01);  // 0.25 ms.
    EXPECT_DOUBLE_EQ(rate, 1.0);
    const f64 late = lock.update(10.0, 9.9, 0.5, 0.01);
    EXPECT_GT(late, 1.0);
    EXPECT_NEAR(lock.error_beats(), 0.1, 1e-9);
    lock.reset();
    EXPECT_DOUBLE_EQ(lock.error_beats(), 0.0);
}

}  // namespace
