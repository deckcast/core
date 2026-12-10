// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/fx/effects.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <vector>

#include "fx_test_util.hpp"

namespace {

using dc::fx::test::max_step;
using dc::fx::test::prepare;
using dc::fx::test::rms_db;
using dc::fx::test::run;
using dc::fx::test::sine;

/// Makes mono audio with one impulse of 1.0 at frame 0.
std::vector<float> impulse(std::size_t frames, std::size_t channels = 1) {
    std::vector<float> audio(frames * channels, 0.0F);
    for (std::size_t c = 0; c < channels; ++c) {
        audio[c] = 1.0F;
    }
    return audio;
}

/// Checks that the filter at the centre does not change the audio.
TEST(Filter, CentrePassesAudio) {
    dc::fx::Filter filter;
    prepare(filter, 2);
    auto audio = sine(1000.0, 4800, 2);
    const auto original = audio;
    run(filter, audio, 2);
    EXPECT_EQ(audio, original);
}

/// Checks that the left end is a low-pass filter and the right end is a high-pass filter.
TEST(Filter, EndsCutHighAndLow) {
    dc::fx::Filter filter;
    prepare(filter, 1);
    filter.set_param(dc::fx::Filter::position, -1.0F);
    filter.reset();
    auto high = sine(5000.0, 9600);
    run(filter, high, 1);
    EXPECT_LT(rms_db(high, 1, 0, 4800), -40.0);

    filter.set_param(dc::fx::Filter::position, 1.0F);
    filter.reset();
    auto low = sine(100.0, 9600);
    run(filter, low, 1);
    EXPECT_LT(rms_db(low, 1, 0, 4800), -40.0);
}

/// Checks that a fast sweep from one end to the other stays smooth and bounded.
TEST(Filter, SweepDoesNotClick) {
    dc::fx::Filter filter;
    prepare(filter, 1);
    filter.set_param(dc::fx::Filter::position, -1.0F);
    filter.reset();
    auto audio = sine(440.0, 48000);
    const std::size_t block = 480;
    for (std::size_t start = 0; start < audio.size(); start += block) {
        const float pos = -1.0F + 2.0F * static_cast<float>(start) / static_cast<float>(audio.size());
        filter.set_param(dc::fx::Filter::position, pos);
        filter.process(std::span<float>(audio).subspan(start, block), 1);
    }
    for (const float s : audio) {
        ASSERT_TRUE(std::isfinite(s));
        ASSERT_LT(std::abs(s), 1.5F);
    }
    EXPECT_LT(max_step(audio, 1, 0), 0.1F);
}

/// Checks the echo times and the feedback decay of a tempo-synced echo.
TEST(Echo, RepeatsOnTheBeat) {
    dc::fx::Echo echo;
    echo.set_tempo(120.0);
    echo.set_param(dc::fx::Echo::beats, 0.5F);
    echo.set_param(dc::fx::Echo::feedback, 0.5F);
    echo.set_param(dc::fx::Echo::wet, 1.0F);
    prepare(echo, 1);
    auto audio = impulse(40000);
    run(echo, audio, 1);
    EXPECT_FLOAT_EQ(audio[0], 1.0F);
    EXPECT_NEAR(audio[12000], 1.0F, 1e-5);
    EXPECT_NEAR(audio[24000], 0.5F, 1e-5);
    EXPECT_NEAR(audio[36000], 0.25F, 1e-5);
    EXPECT_NEAR(audio[18000], 0.0F, 1e-6);
}

/// Checks that with the send at 0 new audio gets no echo, but the old echoes continue.
TEST(Echo, SendZeroLetsTheTailSpillOver) {
    dc::fx::Echo echo;
    echo.set_tempo(120.0);
    echo.set_param(dc::fx::Echo::beats, 0.25F);
    echo.set_param(dc::fx::Echo::wet, 1.0F);
    echo.set_param(dc::fx::Echo::feedback, 0.0F);
    prepare(echo, 1);
    auto first = impulse(100);
    run(echo, first, 1);
    echo.set_param(dc::fx::Echo::send, 0.0F);
    std::vector<float> rest(12000, 0.0F);
    rest[4000] = 1.0F;  // Audio after the send is closed. It must not echo.
    run(echo, rest, 1);
    EXPECT_NEAR(rest[5900], 1.0F, 1e-5);   // The echo of frame 0, at frame 6000.
    EXPECT_NEAR(rest[10000], 0.0F, 1e-3);  // No echo of the audio at frame 4100.
}

/// Checks that ping-pong mode puts the first echo on the left and the second on the right.
TEST(Echo, PingPongAlternates) {
    dc::fx::Echo echo;
    echo.set_tempo(120.0);
    echo.set_param(dc::fx::Echo::beats, 0.25F);
    echo.set_param(dc::fx::Echo::wet, 1.0F);
    echo.set_param(dc::fx::Echo::feedback, 0.8F);
    echo.set_param(dc::fx::Echo::ping_pong, 1.0F);
    prepare(echo, 2);
    auto audio = impulse(20000, 2);
    run(echo, audio, 2);
    EXPECT_NEAR(audio[6000 * 2], 1.0F, 1e-5);
    EXPECT_NEAR(audio[6000 * 2 + 1], 0.0F, 1e-6);
    EXPECT_NEAR(audio[12000 * 2], 0.0F, 1e-6);
    EXPECT_NEAR(audio[12000 * 2 + 1], 0.8F, 1e-5);
}

/// Checks that a dark tone makes each repeat quieter at high frequencies.
TEST(Echo, ToneFiltersTheRepeats) {
    dc::fx::Echo flat;
    dc::fx::Echo dark;
    for (auto* e : {&flat, &dark}) {
        e->set_tempo(120.0);
        e->set_param(dc::fx::Echo::beats, 0.25F);
        e->set_param(dc::fx::Echo::wet, 1.0F);
        e->set_param(dc::fx::Echo::feedback, 0.9F);
        prepare(*e, 1);
    }
    dark.set_param(dc::fx::Echo::tone, -1.0F);
    auto a = sine(8000.0, 6000);
    a.resize(30000, 0.0F);
    auto b = a;
    run(flat, a, 1);
    run(dark, b, 1);
    EXPECT_LT(rms_db(b, 1, 0, 18000, 24000), rms_db(a, 1, 0, 18000, 24000) - 20.0);
}

/// Checks that the reverb adds a tail that decays, and does nothing at wet 0.
TEST(Reverb, TailDecays) {
    dc::fx::Reverb reverb;
    reverb.set_param(dc::fx::Reverb::wet, 1.0F);
    prepare(reverb, 2);
    auto audio = impulse(96000, 2);
    run(reverb, audio, 2);
    for (const float s : audio) {
        ASSERT_TRUE(std::isfinite(s));
    }
    const double early = rms_db(audio, 2, 0, 4800, 9600);
    const double late = rms_db(audio, 2, 0, 72000, 96000);
    EXPECT_GT(early, -60.0);
    EXPECT_LT(late, early - 20.0);

    dc::fx::Reverb dry;
    dry.set_param(dc::fx::Reverb::wet, 0.0F);
    prepare(dry, 2);
    auto music = sine(440.0, 4800, 2);
    const auto original = music;
    run(dry, music, 2);
    EXPECT_EQ(music, original);
}

/// Checks that a mono reverb works too.
TEST(Reverb, Mono) {
    dc::fx::Reverb reverb;
    prepare(reverb, 1);
    auto audio = impulse(9600);
    run(reverb, audio, 1);
    EXPECT_GT(rms_db(audio, 1, 0, 2400, 9600), -80.0);
}

/// Checks that the flanger at depth 0 is a fixed delay of 0.5 ms, and that mix 0 changes nothing.
TEST(Flanger, FixedDelayAtZeroDepth) {
    dc::fx::Flanger flanger;
    flanger.set_param(dc::fx::Flanger::depth, 0.0F);
    flanger.set_param(dc::fx::Flanger::feedback, 0.0F);
    flanger.set_param(dc::fx::Flanger::mix, 1.0F);
    prepare(flanger, 1);
    auto audio = impulse(100);
    run(flanger, audio, 1);
    EXPECT_NEAR(audio[24], 1.0F, 1e-6);
    EXPECT_NEAR(audio[0], 0.0F, 1e-6);

    dc::fx::Flanger off;
    off.set_param(dc::fx::Flanger::mix, 0.0F);
    prepare(off, 2);
    auto music = sine(440.0, 4800, 2);
    const auto original = music;
    run(off, music, 2);
    EXPECT_EQ(music, original);
}

/// Checks that the flanger stays bounded with high feedback.
TEST(Flanger, HighFeedbackStaysBounded) {
    dc::fx::Flanger flanger;
    flanger.set_param(dc::fx::Flanger::feedback, 0.95F);
    prepare(flanger, 2);
    auto audio = sine(300.0, 96000, 2, 1.0F);
    run(flanger, audio, 2);
    for (const float s : audio) {
        ASSERT_TRUE(std::isfinite(s));
        ASSERT_LT(std::abs(s), 4.0F);
    }
}

/// Checks that the phaser makes notches in the spectrum when mixed with the dry audio.
TEST(Phaser, MakesNotches) {
    double lowest = 0.0;
    double highest = -300.0;
    for (double f = 60.0; f < 16000.0; f *= 1.15) {
        dc::fx::Phaser phaser;
        phaser.set_param(dc::fx::Phaser::depth, 0.0F);
        phaser.set_param(dc::fx::Phaser::feedback, 0.0F);
        prepare(phaser, 1);
        auto audio = sine(f, 9600);
        run(phaser, audio, 1);
        const double level = rms_db(audio, 1, 0, 4800) - rms_db(sine(f, 9600), 1, 0, 4800);
        lowest = std::min(lowest, level);
        highest = std::max(highest, level);
    }
    EXPECT_LT(lowest, -15.0);
    EXPECT_GT(highest, -1.0);
}

/// Checks the gate pattern, the duty and the depth.
TEST(Gate, FollowsThePattern) {
    dc::fx::Gate gate;
    prepare(gate, 1);
    gate.set_param(dc::fx::Gate::pattern, 0x5555);
    gate.set_param(dc::fx::Gate::duty, 0.5F);
    EXPECT_FLOAT_EQ(gate.gain_at(0.05), 1.0F);
    EXPECT_FLOAT_EQ(gate.gain_at(0.2), 0.0F);   // Step 0, after the duty.
    EXPECT_FLOAT_EQ(gate.gain_at(0.3), 0.0F);   // Step 1 is closed.
    EXPECT_FLOAT_EQ(gate.gain_at(0.55), 1.0F);  // Step 2 is open.
    EXPECT_FLOAT_EQ(gate.gain_at(-0.2), 0.0F);  // Step 15 is closed.
    gate.set_param(dc::fx::Gate::depth, 0.25F);
    EXPECT_FLOAT_EQ(gate.gain_at(0.3), 0.75F);
}

/// Checks that the gate cuts the audio on the beat grid, with smooth edges.
TEST(Gate, CutsOnTheGrid) {
    dc::fx::Gate gate;
    gate.set_tempo(120.0);
    gate.set_param(dc::fx::Gate::pattern, 0x5555);
    gate.set_param(dc::fx::Gate::duty, 1.0F);
    prepare(gate, 1);
    std::vector<float> audio(24000, 1.0F);
    run(gate, audio, 1);
    EXPECT_NEAR(audio[3000], 1.0F, 1e-3);  // Step 0: frames 0 to 5999.
    EXPECT_NEAR(audio[9000], 0.0F, 1e-3);  // Step 1: frames 6000 to 11999.
    EXPECT_NEAR(audio[15000], 1.0F, 1e-3);
    EXPECT_LT(max_step(audio, 1, 0), 0.05F);
}

/// Checks that sync_beat moves the gate pattern.
TEST(Gate, SyncMovesThePattern) {
    dc::fx::Gate gate;
    gate.set_tempo(120.0);
    gate.set_param(dc::fx::Gate::pattern, 0x5555);
    gate.set_param(dc::fx::Gate::duty, 1.0F);
    prepare(gate, 1);
    gate.sync_beat(0.25);
    gate.reset();
    std::vector<float> audio(3000, 1.0F);
    run(gate, audio, 1);
    EXPECT_NEAR(audio[2000], 0.0F, 1e-3);
}

/// Checks the bit depth and the sample hold of the bitcrusher.
TEST(Bitcrusher, QuantisesAndHolds) {
    dc::fx::Bitcrusher crusher;
    crusher.set_param(dc::fx::Bitcrusher::bits, 2.0F);
    crusher.set_param(dc::fx::Bitcrusher::downsample, 4.0F);
    prepare(crusher, 1);
    auto audio = sine(300.0, 4800, 1, 0.9F);
    run(crusher, audio, 1);
    for (std::size_t i = 0; i < audio.size(); ++i) {
        const float v = audio[i] * 2.0F;
        EXPECT_FLOAT_EQ(v, std::round(v)) << i;
        if (i % 4 != 0) {
            EXPECT_FLOAT_EQ(audio[i], audio[i - 1]) << i;
        }
    }
}

/// Makes mono audio where each frame has a different value.
std::vector<float> ramp_signal(std::size_t frames) {
    std::vector<float> audio(frames);
    for (std::size_t i = 0; i < frames; ++i) {
        audio[i] = static_cast<float>(i) * 1e-5F;
    }
    return audio;
}

/// Checks that the beat roll plays the live audio once, then repeats the slice.
TEST(BeatRoll, RepeatsTheSlice) {
    dc::fx::BeatRoll roll;
    roll.set_tempo(120.0);
    roll.set_param(dc::fx::BeatRoll::beats, 0.25F);
    prepare(roll, 1);
    const auto input = ramp_signal(30000);
    auto audio = input;
    roll.set_param(dc::fx::BeatRoll::active, 1.0F);
    run(roll, audio, 1);
    ASSERT_EQ(roll.slice_frames(), 6000U);
    const std::size_t fade = 96;
    for (std::size_t n = 0; n < 6000; ++n) {
        ASSERT_FLOAT_EQ(audio[n], input[n]) << n;
    }
    for (std::size_t n = 6000 + fade; n < audio.size(); ++n) {
        const std::size_t pos = fade + (n - 6000 - fade) % 6000;
        if (pos < 6000) {
            ASSERT_FLOAT_EQ(audio[n], input[pos]) << n;
        }
    }
}

/// Checks that the roll returns to the live audio when it stops.
TEST(BeatRoll, StopReturnsToLive) {
    dc::fx::BeatRoll roll;
    roll.set_tempo(120.0);
    prepare(roll, 2);
    auto audio = sine(440.0, 20000, 2);
    roll.set_param(dc::fx::BeatRoll::active, 1.0F);
    run(roll, audio, 2);
    roll.set_param(dc::fx::BeatRoll::active, 0.0F);
    auto later = sine(440.0, 4800, 2);
    const auto original = later;
    run(roll, later, 2, 480);
    EXPECT_FALSE(roll.rolling());
    for (std::size_t i = 2400 * 2; i < later.size(); ++i) {
        ASSERT_FLOAT_EQ(later[i], original[i]) << i;
    }
}

/// Checks that the loop point and the start and stop of a roll do not click.
TEST(BeatRoll, NoClicks) {
    dc::fx::BeatRoll roll;
    roll.set_tempo(127.0);
    roll.set_param(dc::fx::BeatRoll::beats, 0.125F);
    prepare(roll, 1);
    auto audio = sine(440.0, 48000);
    const std::size_t block = 480;
    for (std::size_t start = 0; start < audio.size(); start += block) {
        if (start == 4800) {
            roll.set_param(dc::fx::BeatRoll::active, 1.0F);
        }
        if (start == 24000) {
            roll.set_param(dc::fx::BeatRoll::beats, 0.5F);
        }
        if (start == 38400) {
            roll.set_param(dc::fx::BeatRoll::active, 0.0F);
        }
        roll.process(std::span<float>(audio).subspan(start, block), 1);
    }
    EXPECT_LT(max_step(audio, 1, 0), 0.06F);
}

/// Checks that a shorter slice takes effect at the loop point.
TEST(BeatRoll, ShorterSliceAtLoopPoint) {
    dc::fx::BeatRoll roll;
    roll.set_tempo(120.0);
    roll.set_param(dc::fx::BeatRoll::beats, 0.5F);
    prepare(roll, 1);
    roll.set_param(dc::fx::BeatRoll::active, 1.0F);
    std::vector<float> audio(2000, 0.0F);
    run(roll, audio, 1);
    roll.set_param(dc::fx::BeatRoll::beats, 0.125F);
    EXPECT_EQ(roll.slice_frames(), 12000U);
    std::vector<float> more(12000, 0.0F);
    run(roll, more, 1);
    EXPECT_EQ(roll.slice_frames(), 3000U);
}

}  // namespace
