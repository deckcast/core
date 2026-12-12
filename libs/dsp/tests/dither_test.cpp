// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/types.hpp>
#include <deckcast/dsp/dither.hpp>
#include <deckcast/dsp/fft.hpp>

#include <gtest/gtest.h>

#include <cmath>
#include <complex>
#include <cstdint>
#include <vector>

#include "test_signals.hpp"

using dc::f32;
using dc::f64;
using dc::s16;
using dc::usize;

namespace {

using dc::dsp::Dither;
using dc::dsp::NoiseShaping;

/// Gives the power of the noise (output minus input) below and above a frequency, as a ratio high/low.
f64 noise_tilt(NoiseShaping shaping) {
    constexpr usize n = 1 << 14;
    auto audio = dc::dsp::test::sine(44100.0, 997.0, n, 1, 0.25F);
    const auto input = audio;
    Dither dither(16, shaping, 42);
    dither.process(audio, 1);
    std::vector<f32> error(n);
    for (usize i = 0; i < n; ++i) {
        error[i] = audio[i] - input[i];
    }
    auto fft = dc::dsp::RealFft::create(n);
    EXPECT_TRUE(fft.ok());
    std::vector<std::complex<f32>> bins(n / 2 + 1);
    fft.value().forward(error, bins);
    f64 low = 0.0;
    f64 high = 0.0;
    const usize split = n / 4;  // 11 kHz.
    for (usize k = 1; k < bins.size(); ++k) {
        (k < split ? low : high) += std::norm(bins[k]);
    }
    return high / low;
}

/// Checks that the output is on the 16-bit grid and that flat TPDF dither has the expected level.
TEST(Dither, QuantisesWithTpdfNoise) {
    auto audio = dc::dsp::test::sine(44100.0, 440.0, 44100, 2, 0.5F);
    const auto input = audio;
    Dither dither(16, NoiseShaping::none, 3);
    EXPECT_DOUBLE_EQ(dither.lsb(), 1.0 / 32768.0);
    dither.process(audio, 2);
    f64 sum = 0.0;
    f64 sum2 = 0.0;
    for (usize i = 0; i < audio.size(); ++i) {
        const f64 steps = static_cast<f64>(audio[i]) * 32768.0;
        ASSERT_EQ(steps, std::round(steps));
        const f64 e = (static_cast<f64>(audio[i]) - input[i]) * 32768.0;
        ASSERT_LE(std::abs(e), 1.5);
        sum += e;
        sum2 += e * e;
    }
    const f64 count = static_cast<f64>(audio.size());
    EXPECT_NEAR(sum / count, 0.0, 0.01);
    // TPDF of ±1 LSB plus rounding: variance 1/6 + 1/12 = 1/4 LSB².
    EXPECT_NEAR(sum2 / count, 0.25, 0.01);
}

/// Checks that noise shaping moves the noise to high frequencies.
TEST(Dither, NoiseShapingMovesNoiseUp) {
    const f64 flat = noise_tilt(NoiseShaping::none);
    const f64 first = noise_tilt(NoiseShaping::first_order);
    const f64 shaped = noise_tilt(NoiseShaping::lipshitz);
    EXPECT_NEAR(flat, 1.0, 0.15);
    EXPECT_GT(first, 3.0 * flat);
    EXPECT_GT(shaped, 3.0 * flat);
}

/// Checks the clipping at full scale, a repeatable sequence and the conversion to integers.
TEST(Dither, ClipsAndConvertsExactly) {
    std::vector<f32> audio{1.5F, -1.5F, 1.0F, -1.0F, 0.0F, 0.0F};
    Dither dither(16, NoiseShaping::lipshitz, 5);
    dither.process(audio, 2);
    EXPECT_FLOAT_EQ(audio[0], 32767.0F / 32768.0F);
    EXPECT_FLOAT_EQ(audio[1], -1.0F);
    std::vector<s16> ints(audio.size());
    dc::dsp::float_to_int16(audio, ints);
    EXPECT_EQ(ints[0], 32767);
    EXPECT_EQ(ints[1], -32768);

    std::vector<f32> a(64, 0.1F);
    std::vector<f32> b(64, 0.1F);
    Dither one(24, NoiseShaping::none, 9);
    Dither two(24, NoiseShaping::none, 9);
    one.process(a, 1);
    two.process(b, 1);
    EXPECT_EQ(a, b);
    EXPECT_DOUBLE_EQ(one.lsb(), 1.0 / 8388608.0);
}

}  // namespace
