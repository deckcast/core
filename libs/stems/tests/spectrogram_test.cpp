// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/stems/spectrogram.hpp>

#include <gtest/gtest.h>

#include <cmath>
#include <complex>
#include <cstddef>
#include <numbers>
#include <vector>

#include "stems_test_util.hpp"

namespace {

using dc::stems::DemucsSpectrogram;
using dc::stems::MdxSpectrogram;

/// Converts interleaved stereo into planar stereo.
std::vector<float> planar(const std::vector<float>& interleaved) {
    const std::size_t frames = interleaved.size() / 2;
    std::vector<float> out(interleaved.size());
    for (std::size_t f = 0; f < frames; ++f) {
        out[f] = interleaved[2 * f];
        out[frames + f] = interleaved[2 * f + 1];
    }
    return out;
}

/// Gives a sample with reflection at both ends, as torch "reflect" padding does.
double reflected(const std::vector<float>& x, std::ptrdiff_t i, std::size_t first, std::size_t length) {
    const auto last = static_cast<std::ptrdiff_t>(length) - 1;
    if (i < 0) {
        i = -i;
    }
    if (i > last) {
        i = 2 * last - i;
    }
    return x[first + static_cast<std::size_t>(i)];
}

/// One bin of the Demucs STFT, calculated directly with a DFT in double precision.
std::complex<double> demucs_bin(const std::vector<float>& x, std::size_t channel, std::size_t segment,
                                std::size_t frame, std::size_t bin) {
    const std::size_t n = DemucsSpectrogram::fft_size;
    const auto start = static_cast<std::ptrdiff_t>(frame * 1024) - 1536;
    std::complex<double> sum{};
    for (std::size_t i = 0; i < n; ++i) {
        const double w = 0.5 - 0.5 * std::cos(2.0 * std::numbers::pi * static_cast<double>(i) / static_cast<double>(n));
        const double v = reflected(x, start + static_cast<std::ptrdiff_t>(i), channel * segment, segment) * w;
        const double phase = -2.0 * std::numbers::pi * static_cast<double>(bin * i) / static_cast<double>(n);
        sum += v * std::complex<double>(std::cos(phase), std::sin(phase));
    }
    return sum / std::sqrt(static_cast<double>(n));
}

/// A segment shorter than one FFT is not valid.
TEST(DemucsSpectrogram, RejectsShortSegments) {
    EXPECT_FALSE(DemucsSpectrogram::create(4096).ok());
    auto s = DemucsSpectrogram::create(343980);
    ASSERT_TRUE(s.ok());
    EXPECT_EQ(s.value().frames(), 336U);
    EXPECT_EQ(s.value().spectrogram_size(), 4U * 2048U * 336U);
}

/// The bins are those of the Demucs STFT, also in the first frame, which uses reflection, and
/// in the last frame. The layout is [channel × 2 + part][bin][frame].
TEST(DemucsSpectrogram, MatchesDirectDft) {
    const std::size_t segment = 16384;
    auto s = DemucsSpectrogram::create(segment);
    ASSERT_TRUE(s.ok());
    auto& spec = s.value();
    const auto x = planar(dc::stems::test::music(segment, 2));
    std::vector<float> out(spec.spectrogram_size());
    spec.forward(x, out);
    const std::size_t t_count = spec.frames();
    for (const std::size_t channel : {0U, 1U}) {
        for (const std::size_t frame : {std::size_t{0}, std::size_t{7}, t_count - 1}) {
            for (const std::size_t bin : {0U, 20U, 117U, 1500U, 2047U}) {
                const auto want = demucs_bin(x, channel, segment, frame, bin);
                const float re = out[((channel * 2) * 2048 + bin) * t_count + frame];
                const float im = out[((channel * 2 + 1) * 2048 + bin) * t_count + frame];
                EXPECT_NEAR(re, want.real(), 2e-3) << channel << " " << frame << " " << bin;
                EXPECT_NEAR(im, want.imag(), 2e-3) << channel << " " << frame << " " << bin;
            }
        }
    }
}

/// The inverse gives the input again, except near the ends of the segment, where Demucs drops
/// the padding frames. Demucs also drops the Nyquist bin, so the test signal has no energy there.
TEST(DemucsSpectrogram, InverseGivesTheInputInside) {
    const std::size_t segment = 16384;
    auto s = DemucsSpectrogram::create(segment);
    ASSERT_TRUE(s.ok());
    auto& spec = s.value();
    const auto x = planar(dc::stems::test::sine(segment, 2, 440.0, 0.5));
    std::vector<float> z(spec.spectrogram_size());
    spec.forward(x, z);
    std::vector<float> y(2 * segment, 0.0F);
    spec.inverse_add(z, y);
    for (std::size_t c = 0; c < 2; ++c) {
        for (std::size_t i = 2560; i < segment - 4096; ++i) {
            ASSERT_NEAR(y[c * segment + i], x[c * segment + i], 1e-4) << c << " " << i;
        }
    }
    // inverse_add adds: a second call doubles the result.
    spec.inverse_add(z, y);
    EXPECT_NEAR(y[5000], 2.0F * x[5000], 2e-4);
}

/// Settings that do not give a valid transform fail.
TEST(MdxSpectrogram, RejectsBadSettings) {
    EXPECT_FALSE(MdxSpectrogram::create(1000, 1024, 256, 256).ok());   // Not a PFFFT size.
    EXPECT_FALSE(MdxSpectrogram::create(2048, 1024, 2000, 256).ok());  // dim_f > n_fft / 2 + 1.
    EXPECT_FALSE(MdxSpectrogram::create(2048, 1024, 1024, 2).ok());    // The chunk is too short.
    auto s = MdxSpectrogram::create(6144, 1024, 3072, 256);
    ASSERT_TRUE(s.ok());
    EXPECT_EQ(s.value().chunk(), 1024U * 255U);
}

/// A tone between the removed low bins and dim_f comes back unchanged. Near the chunk ends, the
/// sudden start of the tone has energy in the removed bins, so the test does not check there.
TEST(MdxSpectrogram, InverseGivesTheInput) {
    auto s = MdxSpectrogram::create(2048, 1024, 1024, 16);
    ASSERT_TRUE(s.ok());
    auto& spec = s.value();
    const std::size_t chunk = spec.chunk();
    const auto x = planar(dc::stems::test::sine(chunk, 2, 1000.0, 0.5));
    std::vector<float> z(spec.spectrogram_size());
    spec.forward(x, z);
    // The 3 lowest bins are 0.
    EXPECT_EQ(z[0], 0.0F);
    EXPECT_EQ(z[2 * 16], 0.0F);
    std::vector<float> y(2 * chunk);
    spec.inverse(z, y);
    for (std::size_t c = 0; c < 2; ++c) {
        for (std::size_t i = 2048; i < chunk - 2048; ++i) {
            ASSERT_NEAR(y[c * chunk + i], x[c * chunk + i], 1e-4) << c << " " << i;
        }
    }
}

/// The bins above dim_f are removed: a tone above dim_f does not come back.
TEST(MdxSpectrogram, RemovesBinsAboveDimF) {
    auto s = MdxSpectrogram::create(2048, 1024, 512, 16);  // dim_f 512: up to about 11 kHz.
    ASSERT_TRUE(s.ok());
    auto& spec = s.value();
    const std::size_t chunk = spec.chunk();
    const auto x = planar(dc::stems::test::sine(chunk, 2, 16000.0, 0.5));
    std::vector<float> z(spec.spectrogram_size());
    spec.forward(x, z);
    std::vector<float> y(2 * chunk);
    spec.inverse(z, y);
    double peak = 0.0;
    for (std::size_t i = 2048; i < chunk - 2048; ++i) {
        peak = std::max(peak, static_cast<double>(std::abs(y[i])));
    }
    EXPECT_LT(peak, 1e-3);
}

}  // namespace
