// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/dsp/meter.hpp>

#include <deckcast/base/types.hpp>

#include <gtest/gtest.h>

#include <cmath>
#include <vector>

#include "test_signals.hpp"

using dc::f32;
using dc::f64;
using dc::usize;

namespace {

constexpr f64 sr = 48000.0;
constexpr usize block = 480;  // 10 ms

/// Checks peak() and rms() on known signals.
TEST(Meter, PeakAndRms) {
    const std::vector<f32> audio{0.5F, -0.8F, 0.1F};
    EXPECT_FLOAT_EQ(dc::dsp::peak(audio), 0.8F);
    EXPECT_FLOAT_EQ(dc::dsp::rms(std::vector<f32>{}), 0.0F);
    const auto s = dc::dsp::test::sine(sr, 1000.0, 48000);
    EXPECT_NEAR(dc::dsp::rms(s), 1.0F / std::sqrt(2.0F), 1e-3F);
}

/// Checks that a new meter shows silence.
TEST(PeakMeter, StartsSilent) {
    const dc::dsp::PeakMeter meter(sr);
    EXPECT_FLOAT_EQ(meter.level(0), 0.0F);
    EXPECT_FLOAT_EQ(meter.held_peak(0), 0.0F);
    EXPECT_FLOAT_EQ(meter.level(99), 0.0F);
}

/// Checks that the level follows a peak at once and that each channel is measured on its own.
TEST(PeakMeter, FollowsPeakPerChannel) {
    dc::dsp::PeakMeter meter(sr);
    std::vector<f32> stereo(block * 2, 0.0F);
    stereo[10] = 0.5F;    // left
    stereo[11] = -0.25F;  // right
    meter.process(stereo, 2);
    EXPECT_NEAR(meter.level(0), 0.5F, 1e-5F);
    EXPECT_NEAR(meter.level(1), 0.25F, 1e-5F);
    EXPECT_NEAR(meter.held_peak(0), 0.5F, 1e-5F);
}

/// Checks the release rate: after one second of silence the level is 20 dB lower.
TEST(PeakMeter, ReleasesAtRate) {
    dc::dsp::PeakMeter meter(sr, 1500.0, 20.0);
    std::vector<f32> audio(block, 0.0F);
    audio[0] = 1.0F;
    meter.process(audio, 1);
    const std::vector<f32> silence(block, 0.0F);
    for (int i = 0; i < 100; ++i) {
        meter.process(silence, 1);
    }
    EXPECT_NEAR(meter.level(0), 0.1F, 1e-3F);
}

/// Checks that the held peak stays for the hold time and then falls.
TEST(PeakMeter, HoldsThenFalls) {
    dc::dsp::PeakMeter meter(sr, 500.0, 20.0);
    std::vector<f32> audio(block, 0.0F);
    audio[0] = 1.0F;
    meter.process(audio, 1);
    const std::vector<f32> silence(block, 0.0F);
    for (int i = 0; i < 40; ++i) {  // 400 ms
        meter.process(silence, 1);
    }
    EXPECT_FLOAT_EQ(meter.held_peak(0), 1.0F);
    for (int i = 0; i < 60; ++i) {  // to 1000 ms
        meter.process(silence, 1);
    }
    EXPECT_LT(meter.held_peak(0), 1.0F);
    EXPECT_GE(meter.held_peak(0), meter.level(0));
}

/// Checks that reset() clears the outputs.
TEST(PeakMeter, Reset) {
    dc::dsp::PeakMeter meter(sr);
    const std::vector<f32> audio(block, 0.5F);
    meter.process(audio, 1);
    meter.reset();
    EXPECT_FLOAT_EQ(meter.level(0), 0.0F);
    EXPECT_FLOAT_EQ(meter.held_peak(0), 0.0F);
}

}  // namespace
