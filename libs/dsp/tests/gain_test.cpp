// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/dsp/gain.hpp>

#include <deckcast/base/types.hpp>

#include <gtest/gtest.h>

#include <vector>

using dc::f32;

namespace {

/// Checks known decibel values and the silence limit.
TEST(Gain, DbConversion) {
    EXPECT_FLOAT_EQ(dc::dsp::db_to_gain(0.0F), 1.0F);
    EXPECT_NEAR(dc::dsp::db_to_gain(-6.0206F), 0.5F, 1e-5F);
    EXPECT_NEAR(dc::dsp::db_to_gain(20.0F), 10.0F, 1e-4F);
    EXPECT_FLOAT_EQ(dc::dsp::db_to_gain(dc::dsp::silence_db), 0.0F);
    EXPECT_NEAR(dc::dsp::gain_to_db(0.5F), -6.0206F, 1e-4F);
    EXPECT_FLOAT_EQ(dc::dsp::gain_to_db(0.0F), dc::dsp::silence_db);
    EXPECT_FLOAT_EQ(dc::dsp::gain_to_db(-1.0F), dc::dsp::silence_db);
}

/// Checks that a value survives a conversion to decibels and back.
TEST(Gain, RoundTrip) {
    for (const f32 g : {0.001F, 0.1F, 0.7F, 1.0F, 4.0F}) {
        EXPECT_NEAR(dc::dsp::db_to_gain(dc::dsp::gain_to_db(g)), g, g * 1e-5F);
    }
}

/// Checks that apply_gain multiplies each sample.
TEST(Gain, ApplyGain) {
    std::vector<f32> audio{1.0F, -0.5F, 0.25F};
    dc::dsp::apply_gain(audio, 2.0F);
    EXPECT_EQ(audio, (std::vector<f32>{2.0F, -1.0F, 0.5F}));
}

/// Checks that a ramp moves in equal steps and stops on its target.
TEST(GainRamp, RampsLinearly) {
    dc::dsp::GainRamp ramp(0.0F, 4);
    EXPECT_TRUE(ramp.settled());
    ramp.set_target(1.0F);
    EXPECT_FALSE(ramp.settled());
    std::vector<f32> audio(6, 1.0F);
    ramp.process(audio, 1);
    EXPECT_EQ(audio, (std::vector<f32>{0.25F, 0.5F, 0.75F, 1.0F, 1.0F, 1.0F}));
    EXPECT_TRUE(ramp.settled());
    EXPECT_FLOAT_EQ(ramp.current(), 1.0F);
}

/// Checks that all channels of a frame get the same gain.
TEST(GainRamp, SameGainPerFrame) {
    dc::dsp::GainRamp ramp(1.0F, 2);
    ramp.set_target(0.0F);
    std::vector<f32> audio(6, 1.0F);
    ramp.process(audio, 2);
    EXPECT_EQ(audio, (std::vector<f32>{0.5F, 0.5F, 0.0F, 0.0F, 0.0F, 0.0F}));
}

/// Checks that a ramp continues across block boundaries.
TEST(GainRamp, ContinuesAcrossBlocks) {
    dc::dsp::GainRamp ramp(0.0F, 8);
    ramp.set_target(1.0F);
    std::vector<f32> a(4, 1.0F);
    ramp.process(a, 1);
    EXPECT_FLOAT_EQ(ramp.current(), 0.5F);
    std::vector<f32> b(4, 1.0F);
    ramp.process(b, 1);
    EXPECT_FLOAT_EQ(b.back(), 1.0F);
    EXPECT_TRUE(ramp.settled());
}

/// Checks that reset() jumps at once and that zero channels changes nothing.
TEST(GainRamp, ResetAndZeroChannels) {
    dc::dsp::GainRamp ramp(1.0F, 64);
    ramp.set_target(0.0F);
    ramp.reset(0.25F);
    EXPECT_TRUE(ramp.settled());
    EXPECT_FLOAT_EQ(ramp.current(), 0.25F);
    std::vector<f32> audio(4, 1.0F);
    ramp.process(audio, 0);
    EXPECT_EQ(audio, (std::vector<f32>(4, 1.0F)));
}

}  // namespace
