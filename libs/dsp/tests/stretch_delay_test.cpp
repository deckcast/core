// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/dsp/stretch_delay.hpp>
#include <deckcast/testing/alloc_guard.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <vector>

#include "test_signals.hpp"

namespace {

using dc::f32;
using dc::f64;
using dc::usize;
using dc::dsp::StretchDelay;
using dc::dsp::test::sine;

constexpr f64 rate = 48000.0;
constexpr usize block = 512;

/// Gives the largest step between two samples of a mono sound.
f32 largest_step(const std::vector<f32>& sound) {
    f32 largest = 0.0F;
    for (usize i = 1; i < sound.size(); ++i) {
        largest = std::max(largest, std::abs(sound[i] - sound[i - 1]));
    }
    return largest;
}

/// Gives the frequency of a sine from the number of times that it goes up through zero.
f64 frequency_of(const std::vector<f32>& sound) {
    usize count = 0;
    for (usize i = 1; i < sound.size(); ++i) {
        count += sound[i - 1] < 0.0F && sound[i] >= 0.0F ? 1U : 0U;
    }
    return static_cast<f64>(count) * rate / static_cast<f64>(sound.size());
}

/// Delays a mono sound in blocks, and sets the target before each block.
template <class Target>
std::vector<f32> run(StretchDelay& delay, std::vector<f32> sound, Target target) {
    for (usize at = 0; at < sound.size(); at += block) {
        delay.set_target(target(at));
        delay.process(std::span<f32>(sound).subspan(at, std::min(block, sound.size() - at)), 1);
    }
    return sound;
}

/// Checks that a delay of 0 does not change the audio.
TEST(StretchDelay, ZeroIsExact) {
    StretchDelay delay(rate, 2, 48000);
    const auto source = sine(rate, 440.0, 10000, 2);
    auto audio = source;
    delay.process(audio, 2);
    EXPECT_EQ(audio, source);
    EXPECT_EQ(delay.depth(), 0U);
}

/// Checks a build of 2 s in 20 s, with the same pitch, the same level and no click.
TEST(StretchDelay, BuildKeepsThePitch) {
    const usize full = 96000;
    StretchDelay delay(rate, 1, full);
    const auto out = run(delay, sine(rate, 330.0, 48000 * 24), [full](usize at) { return std::min(full, at / 10); });
    EXPECT_NEAR(static_cast<f64>(delay.depth()), static_cast<f64>(full), rate * 0.0025);
    EXPECT_NEAR(frequency_of(out), 330.0, 1.0);
    EXPECT_LT(largest_step(out), 0.0475F);  // The largest step of the sine is 0.0432.
    EXPECT_NEAR(dc::dsp::test::channel_rms_db(out, 1, 0, 0), -3.01, 0.1);
}

/// Checks that the delay goes back to exactly 0, with the same pitch.
TEST(StretchDelay, LeaveEndsAtZero) {
    StretchDelay delay(rate, 1, 48000);
    static_cast<void>(
        run(delay, sine(rate, 330.0, 48000 * 6), [](usize at) { return std::min<usize>(48000, at / 5); }));
    const auto out =
        run(delay, sine(rate, 330.0, 48000 * 12), [](usize at) { return 48000 - std::min<usize>(48000, at / 10); });
    EXPECT_EQ(delay.depth(), 0U);
    EXPECT_NEAR(frequency_of(out), 330.0, 1.0);
}

/// Checks that a dump removes the newest audio and only that.
TEST(StretchDelay, DumpRemovesTheNewest) {
    StretchDelay delay(rate, 1, 48000);
    static_cast<void>(run(delay, sine(rate, 330.0, 48000 * 8, 1, 0.2F), [](usize) { return usize{48000}; }));
    const usize before = delay.depth();
    std::vector<f32> bad(24000, 0.9F);
    delay.process(bad, 1);
    delay.dump(30000);
    std::vector<f32> rest(48000, 0.1F);
    delay.process(std::span<f32>(rest).first(block), 1);
    EXPECT_NEAR(static_cast<f64>(delay.depth()), static_cast<f64>(before) - 30000.0, 1000.0);
    delay.process(std::span<f32>(rest).subspan(block), 1);
    EXPECT_LT(*std::max_element(rest.begin(), rest.end()), 0.21F);
}

/// Checks that a dump of more audio than the delay has gives the live sound.
TEST(StretchDelay, DumpOfAllIsLive) {
    StretchDelay delay(rate, 1, 9600);
    static_cast<void>(run(delay, sine(rate, 330.0, 48000 * 2), [](usize) { return usize{9600}; }));
    delay.dump(48000);
    std::vector<f32> live(4800, 0.5F);
    delay.process(live, 1);
    EXPECT_EQ(delay.depth(), 0U);
    EXPECT_EQ(live.back(), 0.5F);
}

/// Checks that a target that is much shorter makes one jump, and that reset() removes all the audio.
TEST(StretchDelay, JumpsAndResets) {
    StretchDelay delay(rate, 1, 48000);
    static_cast<void>(run(delay, sine(rate, 330.0, 48000 * 8), [](usize) { return usize{48000}; }));
    EXPECT_GT(delay.depth(), 47000U);
    delay.set_target(0);
    std::vector<f32> audio(4800, 0.0F);
    delay.process(audio, 1);
    EXPECT_EQ(delay.depth(), 0U);
    delay.set_target(4800);
    audio.assign(48000, 0.0F);
    delay.process(audio, 1);
    EXPECT_GT(delay.depth(), 4600U);
    delay.reset();
    EXPECT_EQ(delay.depth(), 0U);
}

/// Checks that the audio thread does not allocate.
TEST(StretchDelay, DoesNotAllocate) {
    StretchDelay delay(rate, 2, 48000);
    auto audio = sine(rate, 440.0, block, 2);
    const dc::testing::AllocGuard guard;
    for (usize i = 0; i < 400; ++i) {
        delay.set_target(i * 40);
        delay.process(audio, 2);
    }
    delay.dump(4000);
    delay.process(audio, 2);
    EXPECT_EQ(guard.count(), 0U);
}

}  // namespace
