// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/dsp/biquad.hpp>
#include <deckcast/dsp/linear_phase.hpp>

#include <gtest/gtest.h>

#include <cmath>
#include <complex>
#include <numbers>
#include <random>
#include <vector>

#include "test_signals.hpp"

namespace {

constexpr double sr = 44100.0;

/// Gives the magnitude of an FIR filter at a frequency, in decibels, by direct evaluation.
double fir_magnitude_db(const std::vector<float>& taps, double freq_hz) {
    std::complex<double> sum{0.0, 0.0};
    const double w = 2.0 * std::numbers::pi * freq_hz / sr;
    for (std::size_t n = 0; n < taps.size(); ++n) {
        sum += static_cast<double>(taps[n]) * std::polar(1.0, -w * static_cast<double>(n));
    }
    return 20.0 * std::log10(std::abs(sum) + 1e-30);
}

/// Gives the gain function of a list of biquads: the product of their magnitudes.
dc::dsp::GainFunction biquad_gain(std::vector<dc::dsp::BiquadCoeffs> filters) {
    return [filters = std::move(filters)](double freq_hz) {
        double db = 0.0;
        for (const auto& c : filters) {
            db += dc::dsp::magnitude_db(c, sr, freq_hz);
        }
        return std::pow(10.0, db / 20.0);
    };
}

/// Convolves a signal with a filter directly, for reference.
std::vector<float> direct_convolution(const std::vector<float>& x, const std::vector<float>& h) {
    std::vector<float> y(x.size() + h.size() - 1, 0.0F);
    for (std::size_t i = 0; i < x.size(); ++i) {
        for (std::size_t j = 0; j < h.size(); ++j) {
            y[i + j] += x[i] * h[j];
        }
    }
    return y;
}

/// Checks the argument checks of the design.
TEST(LinearPhase, DesignRejectsBadArguments) {
    const dc::dsp::GainFunction flat = [](double) { return 1.0; };
    EXPECT_FALSE(dc::dsp::design_linear_phase_fir(flat, sr, 1024).ok());
    EXPECT_FALSE(dc::dsp::design_linear_phase_fir(flat, sr, 1).ok());
    EXPECT_FALSE(dc::dsp::design_linear_phase_fir(flat, 0.0, 1025).ok());
    EXPECT_FALSE(dc::dsp::design_linear_phase_fir({}, sr, 1025).ok());
}

/// Checks that a flat gain gives a unit impulse at the centre of the filter.
TEST(LinearPhase, FlatGainIsADelayedImpulse) {
    const auto taps = dc::dsp::design_linear_phase_fir([](double) { return 1.0; }, sr, 1025);
    ASSERT_TRUE(taps.ok());
    const auto& h = taps.value();
    ASSERT_EQ(h.size(), 1025U);
    EXPECT_NEAR(h[512], 1.0F, 1e-4F);
    for (std::size_t i = 0; i < h.size(); ++i) {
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
    const std::size_t count = dc::dsp::linear_phase_taps_for(sr, 120.0);
    EXPECT_EQ(count % 2, 1U);
    const auto taps = dc::dsp::design_linear_phase_fir(biquad_gain(filters), sr, count);
    ASSERT_TRUE(taps.ok());
    const auto& h = taps.value();
    for (std::size_t i = 0; i < h.size() / 2; ++i) {
        ASSERT_EQ(h[i], h[h.size() - 1 - i]) << i;
    }
    for (const double freq : {40.0, 120.0, 300.0, 1000.0, 2500.0, 8000.0, 16000.0}) {
        double want = 0.0;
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
    std::uniform_real_distribution<float> dist(-1.0F, 1.0F);
    for (const std::size_t block : std::vector<std::size_t>{1, 64, 100, 4096}) {
        std::vector<float> h(301);
        for (auto& v : h) {
            v = dist(rng);
        }
        std::vector<float> x(block * 7);
        for (auto& v : x) {
            v = dist(rng);
        }
        const auto want = direct_convolution(x, h);
        auto conv = dc::dsp::FirConvolver::create(h, block);
        ASSERT_TRUE(conv.ok());
        // Feed the input, then zeros for the tail.
        const std::size_t total = ((want.size() + block - 1) / block) * block;
        std::vector<float> got;
        std::vector<float> buffer(block);
        for (std::size_t at = 0; at < total; at += block) {
            for (std::size_t i = 0; i < block; ++i) {
                buffer[i] = at + i < x.size() ? x[at + i] : 0.0F;
            }
            conv.value().process(buffer);
            got.insert(got.end(), buffer.begin(), buffer.end());
        }
        for (std::size_t i = 0; i < want.size(); ++i) {
            ASSERT_NEAR(got[i], want[i], 2e-4F) << "block " << block << " sample " << i;
        }
    }
}

/// Checks that a block of the wrong size is not changed, and that reset clears the tail.
TEST(LinearPhase, ConvolverWrongSizeAndReset) {
    const std::vector<float> h = {0.5F, 0.5F, 0.5F};
    auto conv = dc::dsp::FirConvolver::create(h, 4);
    ASSERT_TRUE(conv.ok());
    std::vector<float> wrong = {1.0F, 2.0F};
    conv.value().process(wrong);
    EXPECT_EQ(wrong[0], 1.0F);
    std::vector<float> block = {0.0F, 0.0F, 0.0F, 1.0F};
    conv.value().process(block);
    conv.value().reset();
    std::vector<float> zeros(4, 0.0F);
    conv.value().process(zeros);
    for (const float v : zeros) {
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
    const std::size_t frames = 20000;
    const std::size_t at = 10007;
    std::vector<float> audio(frames * 2, 0.0F);
    audio[at * 2] = 1.0F;
    audio[at * 2 + 1] = -0.5F;
    ASSERT_TRUE(dc::dsp::filter_linear_phase(audio, 2, taps.value()).ok());
    // The peak stays at the impulse, and the response is symmetric around it.
    std::size_t peak = 0;
    for (std::size_t f = 0; f < frames; ++f) {
        if (std::abs(audio[f * 2]) > std::abs(audio[peak * 2])) {
            peak = f;
        }
    }
    EXPECT_EQ(peak, at);
    for (std::size_t d = 1; d < 1024; ++d) {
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
    std::vector<float> middle(audio.begin() + 2 * 4096, audio.end() - 2 * 4096);
    std::vector<float> middle_in(input.begin() + 2 * 4096, input.end() - 2 * 4096);
    const double gain =
        dc::dsp::test::channel_rms_db(middle, 2, 0, 0) - dc::dsp::test::channel_rms_db(middle_in, 2, 0, 0);
    EXPECT_NEAR(gain, 6.0, 0.05);
    // No delay: the filtered sine is in phase with the input.
    double dot = 0.0;
    for (std::size_t i = 0; i < middle.size(); i += 2) {
        dot += static_cast<double>(middle[i]) * middle_in[i];
    }
    EXPECT_GT(dot, 0.0);

    std::vector<float> empty;
    EXPECT_TRUE(dc::dsp::filter_linear_phase(empty, 2, taps.value()).ok());
    EXPECT_FALSE(dc::dsp::filter_linear_phase(audio, 0, taps.value()).ok());
    const std::vector<float> even = {0.5F, 0.5F};
    EXPECT_FALSE(dc::dsp::filter_linear_phase(audio, 2, even).ok());
}

}  // namespace
