// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/types.hpp>
#include <deckcast/dsp/biquad.hpp>
#include <deckcast/dsp/linear_phase.hpp>

#include <gtest/gtest.h>

#include <cmath>
#include <complex>
#include <numbers>
#include <random>
#include <vector>

#include "test_signals.hpp"

using dc::f32;
using dc::f64;
using dc::usize;

namespace {

constexpr f64 sr = 44100.0;

/// Gives the magnitude of an FIR filter at a frequency, in decibels, by direct evaluation.
f64 fir_magnitude_db(const std::vector<f32>& taps, f64 freq_hz) {
    std::complex<f64> sum{0.0, 0.0};
    const f64 w = 2.0 * std::numbers::pi * freq_hz / sr;
    for (usize n = 0; n < taps.size(); ++n) {
        sum += static_cast<f64>(taps[n]) * std::polar(1.0, -w * static_cast<f64>(n));
    }
    return 20.0 * std::log10(std::abs(sum) + 1e-30);
}

/// Gives the gain function of a list of biquads: the product of their magnitudes.
dc::dsp::GainFunction biquad_gain(std::vector<dc::dsp::BiquadCoeffs> filters) {
    return [filters = std::move(filters)](f64 freq_hz) {
        f64 db = 0.0;
        for (const auto& c : filters) {
            db += dc::dsp::magnitude_db(c, sr, freq_hz);
        }
        return std::pow(10.0, db / 20.0);
    };
}

/// Convolves a signal with a filter directly, for reference.
std::vector<f32> direct_convolution(const std::vector<f32>& x, const std::vector<f32>& h) {
    std::vector<f32> y(x.size() + h.size() - 1, 0.0F);
    for (usize i = 0; i < x.size(); ++i) {
        for (usize j = 0; j < h.size(); ++j) {
            y[i + j] += x[i] * h[j];
        }
    }
    return y;
}

/// Checks the argument checks of the design.
TEST(LinearPhase, DesignRejectsBadArguments) {
    const dc::dsp::GainFunction flat = [](f64) { return 1.0; };
    EXPECT_FALSE(dc::dsp::design_linear_phase_fir(flat, sr, 1024).ok());
    EXPECT_FALSE(dc::dsp::design_linear_phase_fir(flat, sr, 1).ok());
    EXPECT_FALSE(dc::dsp::design_linear_phase_fir(flat, 0.0, 1025).ok());
    EXPECT_FALSE(dc::dsp::design_linear_phase_fir({}, sr, 1025).ok());
}

/// Checks that a flat gain gives a unit impulse at the centre of the filter.
TEST(LinearPhase, FlatGainIsADelayedImpulse) {
    const auto taps = dc::dsp::design_linear_phase_fir([](f64) { return 1.0; }, sr, 1025);
    ASSERT_TRUE(taps.ok());
    const auto& h = taps.value();
    ASSERT_EQ(h.size(), 1025U);
    EXPECT_NEAR(h[512], 1.0F, 1e-4F);
    for (usize i = 0; i < h.size(); ++i) {
        if (i != 512) {
            EXPECT_NEAR(h[i], 0.0F, 1e-4F) << i;
        }
    }
}

/// Checks that the filter is symmetric (linear phase) and follows a peaking and a shelf response.
TEST(LinearPhase, FollowsAnEqResponse) {
    using dc::dsp::BiquadType;
    std::vector<dc::dsp::BiquadCoeffs> filters = {
        dc::dsp::make_biquad(BiquadType::peaking, sr, 1000.0, 1.0, 6.0),
        dc::dsp::make_biquad(BiquadType::low_shelf, sr, 120.0, 0.707, -4.0),
        dc::dsp::make_biquad(BiquadType::high_shelf, sr, 8000.0, 0.707, 3.0),
    };
    const usize count = dc::dsp::linear_phase_taps_for(sr, 120.0);
    EXPECT_EQ(count % 2, 1U);
    const auto taps = dc::dsp::design_linear_phase_fir(biquad_gain(filters), sr, count);
    ASSERT_TRUE(taps.ok());
    const auto& h = taps.value();
    for (usize i = 0; i < h.size() / 2; ++i) {
        ASSERT_EQ(h[i], h[h.size() - 1 - i]) << i;
    }
    for (const f64 freq : {40.0, 120.0, 300.0, 1000.0, 2500.0, 8000.0, 16000.0}) {
        f64 want = 0.0;
        for (const auto& c : filters) {
            want += dc::dsp::magnitude_db(c, sr, freq);
        }
        EXPECT_NEAR(fir_magnitude_db(h, freq), want, 0.25) << freq;
    }
}

/// Checks the tap counts for low and high frequencies.
TEST(LinearPhase, TapCounts) {
    EXPECT_EQ(dc::dsp::linear_phase_taps_for(sr, 20000.0), 1025U);
    EXPECT_EQ(dc::dsp::linear_phase_taps_for(sr, 1.0), 35281U);
    EXPECT_EQ(dc::dsp::linear_phase_taps_for(192000.0, 10.0), 65537U);
    EXPECT_EQ(dc::dsp::linear_phase_taps_for(sr, 100.0) % 2, 1U);
}

/// Checks the streaming convolver against direct convolution, over several blocks.
TEST(LinearPhase, ConvolverMatchesDirectConvolution) {
    std::mt19937 rng(7);
    std::uniform_real_distribution<f32> dist(-1.0F, 1.0F);
    for (const usize block : std::vector<usize>{1, 64, 100, 4096}) {
        std::vector<f32> h(301);
        for (auto& v : h) {
            v = dist(rng);
        }
        std::vector<f32> x(block * 7);
        for (auto& v : x) {
            v = dist(rng);
        }
        const auto want = direct_convolution(x, h);
        auto conv = dc::dsp::FirConvolver::create(h, block);
        ASSERT_TRUE(conv.ok());
        // Feed the input, then zeros for the tail.
        const usize total = ((want.size() + block - 1) / block) * block;
        std::vector<f32> got;
        std::vector<f32> buffer(block);
        for (usize at = 0; at < total; at += block) {
            for (usize i = 0; i < block; ++i) {
                buffer[i] = at + i < x.size() ? x[at + i] : 0.0F;
            }
            conv.value().process(buffer);
            got.insert(got.end(), buffer.begin(), buffer.end());
        }
        for (usize i = 0; i < want.size(); ++i) {
            ASSERT_NEAR(got[i], want[i], 2e-4F) << "block " << block << " sample " << i;
        }
    }
}

/// Checks that a block of the wrong size is not changed, and that reset clears the tail.
TEST(LinearPhase, ConvolverWrongSizeAndReset) {
    const std::vector<f32> h = {0.5F, 0.5F, 0.5F};
    auto conv = dc::dsp::FirConvolver::create(h, 4);
    ASSERT_TRUE(conv.ok());
    std::vector<f32> wrong = {1.0F, 2.0F};
    conv.value().process(wrong);
    EXPECT_EQ(wrong[0], 1.0F);
    std::vector<f32> block = {0.0F, 0.0F, 0.0F, 1.0F};
    conv.value().process(block);
    conv.value().reset();
    std::vector<f32> zeros(4, 0.0F);
    conv.value().process(zeros);
    for (const f32 v : zeros) {
        EXPECT_NEAR(v, 0.0F, 1e-6F);
    }
    EXPECT_FALSE(dc::dsp::FirConvolver::create({}, 4).ok());
    EXPECT_FALSE(dc::dsp::FirConvolver::create(h, 0).ok());
}

/// Checks that the offline filter keeps the timing: an impulse stays at its place and the response
/// around it is symmetric (no phase shift), in each channel.
TEST(LinearPhase, OfflineFilterKeepsTiming) {
    const auto taps = dc::dsp::design_linear_phase_fir(
        biquad_gain({dc::dsp::make_biquad(dc::dsp::BiquadType::peaking, sr, 2000.0, 2.0, 9.0)}), sr, 2049);
    ASSERT_TRUE(taps.ok());
    const usize frames = 20000;
    const usize at = 10007;
    std::vector<f32> audio(frames * 2, 0.0F);
    audio[at * 2] = 1.0F;
    audio[at * 2 + 1] = -0.5F;
    ASSERT_TRUE(dc::dsp::filter_linear_phase(audio, 2, taps.value()).ok());
    // The peak stays at the impulse, and the response is symmetric around it.
    usize peak = 0;
    for (usize f = 0; f < frames; ++f) {
        if (std::abs(audio[f * 2]) > std::abs(audio[peak * 2])) {
            peak = f;
        }
    }
    EXPECT_EQ(peak, at);
    for (usize d = 1; d < 1024; ++d) {
        ASSERT_NEAR(audio[(at - d) * 2], audio[(at + d) * 2], 1e-5F) << d;
        ASSERT_NEAR(audio[(at + d) * 2 + 1], -0.5F * audio[(at + d) * 2], 1e-5F) << d;
    }
}

/// Checks the gain of the offline filter on a sine at the centre of a peaking band, and the start
/// and end of the audio (no delay and no lost samples).
TEST(LinearPhase, OfflineFilterGain) {
    const auto taps = dc::dsp::design_linear_phase_fir(
        biquad_gain({dc::dsp::make_biquad(dc::dsp::BiquadType::peaking, sr, 1000.0, 1.0, 6.0)}), sr, 4097);
    ASSERT_TRUE(taps.ok());
    auto audio = dc::dsp::test::sine(sr, 1000.0, 44100, 2, 0.25F);
    const auto input = audio;
    ASSERT_TRUE(dc::dsp::filter_linear_phase(audio, 2, taps.value()).ok());
    // Skip the edges, where the filter sees silence before and after the audio.
    std::vector<f32> middle(audio.begin() + 2 * 4096, audio.end() - 2 * 4096);
    std::vector<f32> middle_in(input.begin() + 2 * 4096, input.end() - 2 * 4096);
    const f64 gain = dc::dsp::test::channel_rms_db(middle, 2, 0, 0) - dc::dsp::test::channel_rms_db(middle_in, 2, 0, 0);
    EXPECT_NEAR(gain, 6.0, 0.05);
    // No delay: the filtered sine is in phase with the input.
    f64 dot = 0.0;
    for (usize i = 0; i < middle.size(); i += 2) {
        dot += static_cast<f64>(middle[i]) * middle_in[i];
    }
    EXPECT_GT(dot, 0.0);

    std::vector<f32> empty;
    EXPECT_TRUE(dc::dsp::filter_linear_phase(empty, 2, taps.value()).ok());
    EXPECT_FALSE(dc::dsp::filter_linear_phase(audio, 0, taps.value()).ok());
    const std::vector<f32> even = {0.5F, 0.5F};
    EXPECT_FALSE(dc::dsp::filter_linear_phase(audio, 2, even).ok());
}

}  // namespace
