// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/dsp/dynamics.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

#include "test_signals.hpp"

namespace {

using dc::dsp::CompressorSettings;

constexpr double sr = 48000.0;

/// Gives repeatable noise in [-amplitude, amplitude], interleaved.
std::vector<float> noise(std::size_t frames, std::size_t channels, float amplitude, std::uint32_t seed = 7) {
    std::vector<float> out(frames * channels);
    for (auto& v : out) {
        seed = seed * 1664525U + 1013904223U;
        v = amplitude * (static_cast<float>(seed >> 8U) / 8388608.0F - 1.0F);
    }
    return out;
}

/// Checks the static curve: below the threshold, the soft knee, and above the threshold.
TEST(Compressor, StaticCurve) {
    CompressorSettings s;
    s.threshold_db = -20.0;
    s.ratio = 4.0;
    s.knee_db = 0.0;
    EXPECT_DOUBLE_EQ(dc::dsp::compressor_gain_db(s, -30.0), 0.0);
    EXPECT_DOUBLE_EQ(dc::dsp::compressor_gain_db(s, -8.0), -9.0);
    s.knee_db = 6.0;
    EXPECT_DOUBLE_EQ(dc::dsp::compressor_gain_db(s, -23.0), 0.0);
    EXPECT_NEAR(dc::dsp::compressor_gain_db(s, -20.0), -0.75 * 9.0 / 12.0, 1e-12);
    EXPECT_DOUBLE_EQ(dc::dsp::compressor_gain_db(s, -8.0), -9.0);
    s.ratio = 0.5;  // Values below 1 act as 1.
    EXPECT_DOUBLE_EQ(dc::dsp::compressor_gain_db(s, 0.0), 0.0);
}

/// Checks the settled output level of a constant signal, and the makeup gain.
TEST(Compressor, SettlesToTheCurve) {
    dc::dsp::Compressor compressor(sr);
    CompressorSettings s;
    s.threshold_db = -20.0;
    s.ratio = 4.0;
    s.knee_db = 0.0;
    s.attack_ms = 1.0;
    s.makeup_db = 3.0;
    compressor.set(s);
    std::vector<float> audio(48000 * 2, 0.5F);
    compressor.process(audio, 2);
    const double in_db = 20.0 * std::log10(0.5);
    const double expected = in_db + dc::dsp::compressor_gain_db(s, in_db) + 3.0;
    EXPECT_NEAR(20.0 * std::log10(audio.back()), expected, 0.01);
    EXPECT_NEAR(compressor.gain_reduction_db(), -dc::dsp::compressor_gain_db(s, in_db), 0.01);
    EXPECT_EQ(audio[audio.size() - 1], audio[audio.size() - 2]);  // Linked channels.
}

/// Checks the attack and release times: 63 % of the change after one time constant.
TEST(Compressor, AttackAndRelease) {
    dc::dsp::Compressor compressor(sr);
    CompressorSettings s;
    s.threshold_db = -40.0;
    s.ratio = 1000.0;
    s.knee_db = 0.0;
    s.attack_ms = 10.0;
    s.release_ms = 100.0;
    compressor.set(s);
    std::vector<float> loud(480, 0.1F);  // 10 ms at -20 dB: the target reduction is about 20 dB.
    compressor.process(loud, 1);
    const double target = -dc::dsp::compressor_gain_db(s, 20.0 * std::log10(0.1));
    EXPECT_NEAR(compressor.gain_reduction_db() / target, 1.0 - std::exp(-1.0), 0.01);
    std::vector<float> settle(48000, 0.1F);
    compressor.process(settle, 1);
    std::vector<float> quiet(4800, 0.0F);  // 100 ms of silence.
    compressor.process(quiet, 1);
    EXPECT_NEAR(compressor.gain_reduction_db() / target, std::exp(-1.0), 0.01);
}

/// Checks that a signal below the threshold passes without change.
TEST(Compressor, BelowThresholdIsUnchanged) {
    dc::dsp::Compressor compressor(sr);
    auto audio = dc::dsp::test::sine(sr, 1000.0, 4800, 2, 0.05F);
    const auto original = audio;
    compressor.process(audio, 2);
    for (std::size_t i = 0; i < audio.size(); ++i) {
        ASSERT_NEAR(audio[i], original[i], 1e-6F);
    }
}

/// Checks that the three bands sum to a flat magnitude response, and that each band holds its frequencies.
TEST(Crossover, BandsSumFlat) {
    for (const double freq : {20.0, 120.0, 600.0, 2500.0, 9000.0}) {
        dc::dsp::ThreeBandCrossover crossover(sr, 120.0, 2500.0);
        const auto input = dc::dsp::test::sine(sr, freq, 48000, 2, 0.5F);
        std::vector<float> low(input.size());
        std::vector<float> mid(input.size());
        std::vector<float> high(input.size());
        crossover.split(input, low, mid, high, 2);
        std::vector<float> sum(input.size());
        for (std::size_t i = 0; i < sum.size(); ++i) {
            sum[i] = low[i] + mid[i] + high[i];
        }
        const double in_db = dc::dsp::test::channel_rms_db(input, 2, 0, 24000);
        EXPECT_NEAR(dc::dsp::test::channel_rms_db(sum, 2, 1, 24000), in_db, 0.05) << freq;
        const double low_db = dc::dsp::test::channel_rms_db(low, 2, 0, 24000);
        const double high_db = dc::dsp::test::channel_rms_db(high, 2, 0, 24000);
        if (freq < 30.0) {
            EXPECT_NEAR(low_db, in_db, 0.1);
        }
        if (freq > 8000.0) {
            EXPECT_NEAR(high_db, in_db, 0.1);
        }
        if (freq == 120.0) {
            EXPECT_NEAR(low_db, in_db - 6.02, 0.1);  // -6 dB at the crossover.
        }
    }
}

/// Checks that a three-band compressor with ratio 1 keeps the level, and compresses one band only.
TEST(MultibandCompressor, PassThroughAndBandCompression) {
    dc::dsp::MultibandCompressor multiband(sr, 2, 256);
    auto audio = dc::dsp::test::sine(sr, 60.0, 48000, 2, 0.5F);
    dc::dsp::MultibandSettings s;
    for (auto& band : s.bands) {
        band.ratio = 1.0;
    }
    multiband.set(s);
    auto passed = audio;
    multiband.process(passed, 2);
    EXPECT_NEAR(dc::dsp::test::channel_rms_db(passed, 2, 0, 24000), dc::dsp::test::channel_rms_db(audio, 2, 0, 24000),
                0.05);

    multiband.reset();
    s.bands[0].ratio = 8.0;
    s.bands[0].threshold_db = -30.0;
    multiband.set(s);
    auto compressed = audio;
    multiband.process(compressed, 2);
    EXPECT_LT(dc::dsp::test::channel_rms_db(compressed, 2, 0, 24000),
              dc::dsp::test::channel_rms_db(audio, 2, 0, 24000) - 10.0);
    EXPECT_GT(multiband.gain_reduction_db(0), 10.0);
    EXPECT_NEAR(multiband.gain_reduction_db(2), 0.0, 0.5);

    std::vector<float> too_many(30, 1.0F);
    multiband.process(too_many, 3);  // More channels than the buffers: muted.
    EXPECT_TRUE(std::all_of(too_many.begin(), too_many.end(), [](float v) { return v == 0.0F; }));
}

/// Checks that no output sample of the limiter is above the ceiling, for loud noise and for one spike.
TEST(Limiter, NeverExceedsTheCeiling) {
    dc::dsp::Limiter limiter(sr, 2, 2.0);
    dc::dsp::LimiterSettings s;
    s.ceiling_db = -1.0;
    s.input_gain_db = 12.0;
    limiter.set(s);
    auto audio = noise(48000, 2, 0.9F);
    audio[20001] = 1.0F;  // One spike in the second channel.
    limiter.process(audio);
    const double ceiling = std::pow(10.0, -1.0 / 20.0);
    for (const float v : audio) {
        ASSERT_LE(std::abs(v), ceiling + 1e-6);
    }
    EXPECT_GT(limiter.gain_reduction_db(), 6.0);
}

/// Checks that the gain reaches the needed value before a spike, without clipping the spike.
TEST(Limiter, LookAheadAvoidsClipping) {
    dc::dsp::Limiter limiter(sr, 1, 1.0);
    dc::dsp::LimiterSettings s;
    s.ceiling_db = -6.0;
    limiter.set(s);
    std::vector<float> audio(2000, 0.1F);
    audio[1000] = 1.0F;
    auto input = audio;
    limiter.process(audio);
    const std::size_t latency = limiter.latency();
    EXPECT_EQ(latency, 47U);
    const double ceiling = std::pow(10.0, -6.0 / 20.0);
    // The spike comes out at the ceiling, from the gain and not from the clamp.
    EXPECT_NEAR(audio[1000 + latency], ceiling, 1e-4);
    // The gain falls smoothly before the spike: no step larger than the needed change over the window.
    for (std::size_t i = 1000 + 1; i < 1000 + latency; ++i) {
        EXPECT_LE(audio[i], audio[i - 1] + 1e-6F);
    }
    // Before the look-ahead window, the audio is not changed.
    EXPECT_FLOAT_EQ(audio[900 + latency], input[900]);
}

/// Checks that quiet audio comes out the same, late by the latency.
TEST(Limiter, QuietAudioIsDelayedOnly) {
    dc::dsp::Limiter limiter(sr, 2, 2.0);
    auto audio = dc::dsp::test::sine(sr, 440.0, 4800, 2, 0.5F);
    const auto input = audio;
    limiter.process(std::span<float>(audio).first(1000));  // In two parts, to check the state.
    limiter.process(std::span<float>(audio).subspan(1000));
    const std::size_t latency = limiter.latency();
    for (std::size_t f = latency; f < 4800; ++f) {
        ASSERT_EQ(audio[f * 2], input[(f - latency) * 2]);
    }
    for (std::size_t f = 0; f < latency; ++f) {
        ASSERT_EQ(audio[f * 2], 0.0F);
    }
    dc::dsp::Limiter shortest(sr, 1, 0.0);
    EXPECT_EQ(shortest.latency(), 0U);
}

}  // namespace
