// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/dsp/fade.hpp>

#include <deckcast/base/types.hpp>

#include <gtest/gtest.h>

#include <array>

using dc::f32;

namespace {

using dc::dsp::FadeCurve;

constexpr std::array all_curves{FadeCurve::linear, FadeCurve::equal_power, FadeCurve::logarithmic, FadeCurve::s_curve};

/// Checks that each curve starts at 0, ends at 1 and never goes down.
TEST(Fade, CurvesAreMonotonic) {
    for (const auto curve : all_curves) {
        EXPECT_FLOAT_EQ(dc::dsp::fade_in_gain(curve, 0.0F), 0.0F);
        EXPECT_FLOAT_EQ(dc::dsp::fade_in_gain(curve, 1.0F), 1.0F);
        f32 last = 0.0F;
        for (int i = 0; i <= 100; ++i) {
            const f32 g = dc::dsp::fade_in_gain(curve, static_cast<f32>(i) / 100.0F);
            EXPECT_GE(g, last);
            last = g;
        }
    }
}

/// Checks that positions outside [0, 1] are clamped.
TEST(Fade, ClampsPosition) {
    for (const auto curve : all_curves) {
        EXPECT_FLOAT_EQ(dc::dsp::fade_in_gain(curve, -1.0F), 0.0F);
        EXPECT_FLOAT_EQ(dc::dsp::fade_in_gain(curve, 2.0F), 1.0F);
        EXPECT_FLOAT_EQ(dc::dsp::fade_out_gain(curve, 2.0F), 0.0F);
    }
}

/// Checks that a fade-out is the mirror of a fade-in.
TEST(Fade, OutMirrorsIn) {
    for (const auto curve : all_curves) {
        for (int i = 0; i <= 10; ++i) {
            const f32 t = static_cast<f32>(i) / 10.0F;
            EXPECT_FLOAT_EQ(dc::dsp::fade_out_gain(curve, t), dc::dsp::fade_in_gain(curve, 1.0F - t));
        }
    }
}

/// Checks that an equal-power crossfade keeps the total power at 1.
TEST(Fade, EqualPowerKeepsPower) {
    for (int i = 0; i <= 20; ++i) {
        const auto [out, in] = dc::dsp::crossfade_gains(FadeCurve::equal_power, static_cast<f32>(i) / 20.0F);
        EXPECT_NEAR(out * out + in * in, 1.0F, 1e-5F);
    }
}

/// Checks that a linear crossfade keeps the sum of the gains at 1.
TEST(Fade, LinearKeepsSum) {
    const auto [out, in] = dc::dsp::crossfade_gains(FadeCurve::linear, 0.3F);
    EXPECT_NEAR(out + in, 1.0F, 1e-6F);
}

/// Checks the logarithmic curve: the middle is -30 dB.
TEST(Fade, LogarithmicMidpoint) {
    EXPECT_NEAR(dc::dsp::fade_in_gain(FadeCurve::logarithmic, 0.5F), 0.0316228F, 1e-5F);
}

/// Checks that a smooth crossfader keeps constant power over the full travel.
TEST(Crossfader, SmoothContourKeepsPower) {
    for (int i = -10; i <= 10; ++i) {
        const auto [l, r] = dc::dsp::crossfader_gains(static_cast<f32>(i) / 10.0F, 0.0F);
        EXPECT_NEAR(l * l + r * r, 1.0F, 1e-5F) << i;
    }
    const auto [l, r] = dc::dsp::crossfader_gains(-1.0F, 0.0F);
    EXPECT_FLOAT_EQ(l, 1.0F);
    EXPECT_NEAR(r, 0.0F, 1e-6F);
}

/// Checks that a sharp crossfader keeps the two sides at full gain until the edge.
TEST(Crossfader, SharpContourCutsAtEdges) {
    const auto [l_mid, r_mid] = dc::dsp::crossfader_gains(0.0F, 1.0F);
    EXPECT_FLOAT_EQ(l_mid, 1.0F);
    EXPECT_FLOAT_EQ(r_mid, 1.0F);
    const auto [l_near, r_near] = dc::dsp::crossfader_gains(0.9F, 1.0F);
    EXPECT_FLOAT_EQ(l_near, 1.0F);
    EXPECT_FLOAT_EQ(r_near, 1.0F);
    const auto [l_end, r_end] = dc::dsp::crossfader_gains(1.0F, 1.0F);
    EXPECT_NEAR(l_end, 0.0F, 1e-6F);
    EXPECT_FLOAT_EQ(r_end, 1.0F);
}

/// Checks that the crossfader is symmetric about the centre.
TEST(Crossfader, Symmetric) {
    for (const f32 contour : {0.0F, 0.5F, 1.0F}) {
        const auto [l, r] = dc::dsp::crossfader_gains(0.4F, contour);
        const auto [l2, r2] = dc::dsp::crossfader_gains(-0.4F, contour);
        EXPECT_FLOAT_EQ(l, r2);
        EXPECT_FLOAT_EQ(r, l2);
    }
}

}  // namespace
