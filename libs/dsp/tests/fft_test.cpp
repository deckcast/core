// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/types.hpp>
#include <deckcast/dsp/fft.hpp>
#include <deckcast/testing/alloc_guard.hpp>

#include <gtest/gtest.h>

#include <cmath>
#include <complex>
#include <numbers>
#include <vector>

using dc::f32;
using dc::f64;
using dc::usize;

namespace {

using dc::dsp::RealFft;

/// Makes deterministic noise-like test samples.
std::vector<f32> samples(usize n) {
    std::vector<f32> x(n);
    for (usize i = 0; i < n; ++i) {
        x[i] = static_cast<f32>(std::sin(0.37 * static_cast<f64>(i * i % 101)) +
                                0.25 * std::cos(1.3 * static_cast<f64>(i)));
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
    for (const usize n : {64U, 480U}) {
        auto fft = RealFft::create(n);
        ASSERT_TRUE(fft.ok());
        const auto x = samples(n);
        std::vector<std::complex<f32>> bins(n / 2 + 1);
        fft.value().forward(x, bins);
        for (usize k = 0; k <= n / 2; ++k) {
            std::complex<f64> sum = 0.0;
            for (usize i = 0; i < n; ++i) {
                const f64 phase = -2.0 * std::numbers::pi * static_cast<f64>(k * i) / static_cast<f64>(n);
                sum += static_cast<f64>(x[i]) * std::complex<f64>(std::cos(phase), std::sin(phase));
            }
            EXPECT_NEAR(bins[k].real(), sum.real(), 1e-3) << "n " << n << " bin " << k;
            EXPECT_NEAR(bins[k].imag(), sum.imag(), 1e-3) << "n " << n << " bin " << k;
        }
    }
}

/// inverse(forward(x)) gives x.
TEST(Fft, InverseRestoresInput) {
    constexpr usize n = 1024;
    auto fft = RealFft::create(n);
    ASSERT_TRUE(fft.ok());
    const auto x = samples(n);
    std::vector<std::complex<f32>> bins(n / 2 + 1);
    std::vector<f32> back(n);
    fft.value().forward(x, bins);
    fft.value().inverse(bins, back);
    for (usize i = 0; i < n; ++i) {
        EXPECT_NEAR(back[i], x[i], 1e-5);
    }
}

/// A windowed sine has its largest magnitude in the bin of its frequency.
TEST(Fft, MagnitudePeakAtSineFrequency) {
    constexpr usize n = 2048;
    constexpr f64 rate = 48000.0;
    const f64 freq = std::round(1000.0 / (rate / n)) * (rate / n);  // A frequency in the centre of a bin.
    auto fft = RealFft::create(n);
    ASSERT_TRUE(fft.ok());
    const auto window = dc::dsp::hann_window(n);
    std::vector<f32> x(n);
    for (usize i = 0; i < n; ++i) {
        x[i] = window[i] * static_cast<f32>(std::sin(2.0 * std::numbers::pi * freq * static_cast<f64>(i) / rate));
    }
    std::vector<f32> mags(n / 2 + 1);
    fft.value().magnitudes(x, mags);
    usize best = 0;
    for (usize k = 1; k < mags.size(); ++k) {
        if (mags[k] > mags[best]) {
            best = k;
        }
    }
    EXPECT_EQ(best, static_cast<usize>(std::lround(freq / (rate / n))));
    EXPECT_NEAR(mags[best], static_cast<f32>(n) / 4.0F, 1.0F);  // Hann gain 0.5, sine amplitude n / 2.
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
    constexpr usize n = 512;
    auto fft = RealFft::create(n);
    ASSERT_TRUE(fft.ok());
    RealFft moved = std::move(fft).value();
    const auto x = samples(n);
    std::vector<std::complex<f32>> bins(n / 2 + 1, {7.0F, 7.0F});
    std::vector<f32> mags(n / 2 + 1);
    std::vector<f32> back(n);
    {
        const dc::testing::AllocGuard guard;
        moved.forward(std::span<const f32>(x).first(n - 1), bins);
        moved.forward(x, bins);
        moved.inverse(bins, back);
        moved.magnitudes(x, mags);
        EXPECT_EQ(guard.count(), 0U);
    }
    EXPECT_EQ(moved.size(), n);
    EXPECT_NEAR(back[10], x[10], 1e-5);
}

/// The inverse complex FFT gives a complex tone for one bin, also for a negative frequency.
TEST(ComplexInverseFftTest, MakesTones) {
    for (const usize n : {usize{16}, usize{256}, usize{4096}}) {
        auto fft = dc::dsp::ComplexInverseFft::create(n);
        ASSERT_TRUE(fft.ok());
        const auto bins = fft.value().bins();
        ASSERT_EQ(bins.size(), n);
        bins[3] = {0.0F, 2.0F};
        bins[n - 5] = {1.0F, 0.0F};
        const auto out = fft.value().inverse();
        ASSERT_EQ(out.size(), n);
        for (usize i = 0; i < n; ++i) {
            const f64 turn = 2.0 * std::numbers::pi * static_cast<f64>(i) / static_cast<f64>(n);
            const std::complex<f64> expected =
                std::polar(2.0, 3.0 * turn + std::numbers::pi / 2.0) + std::polar(1.0, -5.0 * turn);
            ASSERT_NEAR(out[i].real(), expected.real(), 2e-5) << n << " " << i;
            ASSERT_NEAR(out[i].imag(), expected.imag(), 2e-5) << n << " " << i;
        }
    }
}

/// The inverse complex FFT refuses sizes that PFFFT does not have, and does not allocate.
TEST(ComplexInverseFftTest, SizesAndAllocation) {
    EXPECT_FALSE(dc::dsp::ComplexInverseFft::create(0).ok());
    EXPECT_FALSE(dc::dsp::ComplexInverseFft::create(100).ok());
    auto fft = dc::dsp::ComplexInverseFft::create(256);
    ASSERT_TRUE(fft.ok());
    dc::dsp::ComplexInverseFft moved = std::move(fft).value();
    const dc::testing::AllocGuard guard;
    moved.bins()[0] = {1.0F, 0.0F};
    EXPECT_EQ(moved.inverse()[100].real(), 1.0F);
    EXPECT_EQ(guard.count(), 0U);
}

}  // namespace
