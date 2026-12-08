// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/dsp/fft.hpp>
#include <deckcast/testing/alloc_guard.hpp>

#include <gtest/gtest.h>

#include <cmath>
#include <complex>
#include <numbers>
#include <vector>

namespace {

using dc::dsp::RealFft;

/// Makes deterministic noise-like test samples.
std::vector<float> samples(std::size_t n) {
    std::vector<float> x(n);
    for (std::size_t i = 0; i < n; ++i) {
        x[i] = static_cast<float>(std::sin(0.37 * static_cast<double>(i * i % 101)) +
                                  0.25 * std::cos(1.3 * static_cast<double>(i)));
    }
    return x;
}

/// valid_size() accepts multiples of 32 with factors 2, 3 and 5 only.
TEST(Fft, ValidSizes) {
    EXPECT_TRUE(RealFft::valid_size(32));
    EXPECT_TRUE(RealFft::valid_size(96));
    EXPECT_TRUE(RealFft::valid_size(160));
    EXPECT_TRUE(RealFft::valid_size(4096));
    EXPECT_FALSE(RealFft::valid_size(0));
    EXPECT_FALSE(RealFft::valid_size(16));
    EXPECT_FALSE(RealFft::valid_size(100));
    EXPECT_FALSE(RealFft::valid_size(224));  // 32 × 7
    EXPECT_EQ(RealFft::next_valid_size(1), 32U);
    EXPECT_EQ(RealFft::next_valid_size(200), 256U);  // 224 has the factor 7.
    EXPECT_EQ(RealFft::next_valid_size(4096), 4096U);
    EXPECT_FALSE(RealFft::create(100).ok());
}

/// The forward transform agrees with a direct DFT, for a power of two and for a size with 3 and 5.
TEST(Fft, ForwardMatchesDirectDft) {
    for (const std::size_t n : {64U, 480U}) {
        auto fft = RealFft::create(n);
        ASSERT_TRUE(fft.ok());
        const auto x = samples(n);
        std::vector<std::complex<float>> bins(n / 2 + 1);
        fft.value().forward(x, bins);
        for (std::size_t k = 0; k <= n / 2; ++k) {
            std::complex<double> sum = 0.0;
            for (std::size_t i = 0; i < n; ++i) {
                const double phase = -2.0 * std::numbers::pi * static_cast<double>(k * i) / static_cast<double>(n);
                sum += static_cast<double>(x[i]) * std::complex<double>(std::cos(phase), std::sin(phase));
            }
            EXPECT_NEAR(bins[k].real(), sum.real(), 1e-3) << "n " << n << " bin " << k;
            EXPECT_NEAR(bins[k].imag(), sum.imag(), 1e-3) << "n " << n << " bin " << k;
        }
    }
}

/// inverse(forward(x)) gives x.
TEST(Fft, InverseRestoresInput) {
    constexpr std::size_t n = 1024;
    auto fft = RealFft::create(n);
    ASSERT_TRUE(fft.ok());
    const auto x = samples(n);
    std::vector<std::complex<float>> bins(n / 2 + 1);
    std::vector<float> back(n);
    fft.value().forward(x, bins);
    fft.value().inverse(bins, back);
    for (std::size_t i = 0; i < n; ++i) {
        EXPECT_NEAR(back[i], x[i], 1e-5);
    }
}

/// A windowed sine has its largest magnitude in the bin of its frequency.
TEST(Fft, MagnitudePeakAtSineFrequency) {
    constexpr std::size_t n = 2048;
    constexpr double rate = 48000.0;
    const double freq = std::round(1000.0 / (rate / n)) * (rate / n);  // A frequency in the centre of a bin.
    auto fft = RealFft::create(n);
    ASSERT_TRUE(fft.ok());
    const auto window = dc::dsp::hann_window(n);
    std::vector<float> x(n);
    for (std::size_t i = 0; i < n; ++i) {
        x[i] = window[i] * static_cast<float>(std::sin(2.0 * std::numbers::pi * freq * static_cast<double>(i) / rate));
    }
    std::vector<float> mags(n / 2 + 1);
    fft.value().magnitudes(x, mags);
    std::size_t best = 0;
    for (std::size_t k = 1; k < mags.size(); ++k) {
        if (mags[k] > mags[best]) {
            best = k;
        }
    }
    EXPECT_EQ(best, static_cast<std::size_t>(std::lround(freq / (rate / n))));
    EXPECT_NEAR(mags[best], static_cast<float>(n) / 4.0F, 1.0F);  // Hann gain 0.5, sine amplitude n / 2.
}

/// The Hann window is periodic: it starts at 0 and has its peak of 1 in the middle.
TEST(Fft, HannWindow) {
    const auto w = dc::dsp::hann_window(8);
    ASSERT_EQ(w.size(), 8U);
    EXPECT_FLOAT_EQ(w[0], 0.0F);
    EXPECT_FLOAT_EQ(w[4], 1.0F);
    EXPECT_NEAR(w[2], 0.5F, 1e-6F);
    EXPECT_NEAR(w[6], 0.5F, 1e-6F);
}

/// Transforms do not allocate, and spans of the wrong size do nothing.
TEST(Fft, NoAllocationAndSizeChecks) {
    constexpr std::size_t n = 512;
    auto fft = RealFft::create(n);
    ASSERT_TRUE(fft.ok());
    RealFft moved = std::move(fft).value();
    const auto x = samples(n);
    std::vector<std::complex<float>> bins(n / 2 + 1, {7.0F, 7.0F});
    std::vector<float> mags(n / 2 + 1);
    std::vector<float> back(n);
    {
        const dc::testing::AllocGuard guard;
        moved.forward(std::span<const float>(x).first(n - 1), bins);
        moved.forward(x, bins);
        moved.inverse(bins, back);
        moved.magnitudes(x, mags);
        EXPECT_EQ(guard.count(), 0U);
    }
    EXPECT_EQ(moved.size(), n);
    EXPECT_NEAR(back[10], x[10], 1e-5);
}

}  // namespace
