// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/dsp/eq.hpp>

#include <deckcast/base/types.hpp>

#include <gtest/gtest.h>

#include "test_signals.hpp"

using dc::f64;

namespace {

constexpr f64 sr = 44100.0;

/// Checks that an equaliser with 0 dB on each band is flat.
TEST(ThreeBandEq, FlatAtZero) {
    const dc::dsp::ThreeBandEq eq(sr);
    for (const f64 freq : {20.0, 100.0, 1000.0, 8000.0, 20000.0}) {
        EXPECT_NEAR(eq.magnitude_db(freq), 0.0, 1e-6) << freq;
    }
}

/// Checks that each band changes its own region and leaves the far regions near 0 dB.
TEST(ThreeBandEq, BandsAreSeparate) {
    dc::dsp::ThreeBandEq eq(sr);
    eq.set_gains(-12.0, 0.0, 0.0);
    EXPECT_NEAR(eq.magnitude_db(20.0), -12.0, 0.5);
    EXPECT_NEAR(eq.magnitude_db(10000.0), 0.0, 0.1);
    eq.set_gains(0.0, 6.0, 0.0);
    EXPECT_NEAR(eq.magnitude_db(1000.0), 6.0, 0.01);
    eq.set_gains(0.0, 0.0, 6.0);
    EXPECT_NEAR(eq.magnitude_db(20000.0), 6.0, 0.5);
    EXPECT_NEAR(eq.magnitude_db(50.0), 0.0, 0.1);
}

/// Checks that a deep low cut (a "kill") removes most of the bass.
TEST(ThreeBandEq, LowKill) {
    dc::dsp::ThreeBandEq eq(sr);
    eq.set_gains(-40.0, 0.0, 0.0);
    EXPECT_LT(eq.magnitude_db(30.0), -35.0);
}

/// Checks that processed audio follows the combined response.
TEST(ThreeBandEq, ProcessMatchesResponse) {
    dc::dsp::ThreeBandEq eq(sr);
    eq.set_gains(3.0, -6.0, 2.0);
    auto audio = dc::dsp::test::sine(sr, 1000.0, 44100, 2);
    const f64 in_db = dc::dsp::test::channel_rms_db(audio, 2, 1, 4410);
    eq.process(audio, 2);
    const f64 out_db = dc::dsp::test::channel_rms_db(audio, 2, 1, 4410);
    EXPECT_NEAR(out_db - in_db, eq.magnitude_db(1000.0), 0.05);
}

}  // namespace
