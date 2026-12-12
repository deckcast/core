// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/stems/spectrogram.hpp>

#include <deckcast/base/types.hpp>

#include <gtest/gtest.h>

#include <cmath>
#include <complex>
#include <cstddef>
#include <numbers>
#include <vector>

#include "stems_test_util.hpp"

using dc::f32;
using dc::f64;
using dc::ssize;
using dc::usize;

namespace {

using dc::stems::DemucsSpectrogram;
using dc::stems::MdxSpectrogram;

/// Converts interleaved stereo into planar stereo.
std::vector<f32> planar(const std::vector<f32>& interleaved) {
    const usize frames = interleaved.size() / 2;
    std::vector<f32> out(interleaved.size());
    for (usize f = 0; f < frames; ++f) {
        out[f] = interleaved[2 * f];
        out[frames + f] = interleaved[2 * f + 1];
    }
    return out;
}

/// Gives a sample with reflection at both ends, as torch "reflect" padding does.
f64 reflected(const std::vector<f32>& x, ssize i, usize first, usize length) {
    const auto last = static_cast<ssize>(length) - 1;
    if (i < 0) {
        i = -i;
    }
    if (i > last) {
        i = 2 * last - i;
    }
    return x[first + static_cast<usize>(i)];
}

/// One bin of the Demucs STFT, calculated directly with a DFT in double precision.
std::complex<f64> demucs_bin(const std::vector<f32>& x, usize channel, usize segment, usize frame, usize bin) {
    const usize n = DemucsSpectrogram::fft_size;
    const auto start = static_cast<ssize>(frame * 1024) - 1536;
    std::complex<f64> sum{};
    for (usize i = 0; i < n; ++i) {
        const f64 w = 0.5 - 0.5 * std::cos(2.0 * std::numbers::pi * static_cast<f64>(i) / static_cast<f64>(n));
        const f64 v = reflected(x, start + static_cast<ssize>(i), channel * segment, segment) * w;
        const f64 phase = -2.0 * std::numbers::pi * static_cast<f64>(bin * i) / static_cast<f64>(n);
        sum += v * std::complex<f64>(std::cos(phase), std::sin(phase));
    }
    return sum / std::sqrt(static_cast<f64>(n));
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
    const usize segment = 16384;
    auto s = DemucsSpectrogram::create(segment);
    ASSERT_TRUE(s.ok());
    auto& spec = s.value();
    const auto x = planar(dc::stems::test::music(segment, 2));
    std::vector<f32> out(spec.spectrogram_size());
    spec.forward(x, out);
    const usize t_count = spec.frames();
    for (const usize channel : {0U, 1U}) {
        for (const usize frame : {usize{0}, usize{7}, t_count - 1}) {
            for (const usize bin : {0U, 20U, 117U, 1500U, 2047U}) {
                const auto want = demucs_bin(x, channel, segment, frame, bin);
                const f32 re = out[((channel * 2) * 2048 + bin) * t_count + frame];
                const f32 im = out[((channel * 2 + 1) * 2048 + bin) * t_count + frame];
                EXPECT_NEAR(re, want.real(), 2e-3) << channel << " " << frame << " " << bin;
                EXPECT_NEAR(im, want.imag(), 2e-3) << channel << " " << frame << " " << bin;
            }
        }
    }
}

/// The inverse gives the input again, except near the ends of the segment, where Demucs drops
/// the padding frames. Demucs also drops the Nyquist bin, so the test signal has no energy there.
TEST(DemucsSpectrogram, InverseGivesTheInputInside) {
    const usize segment = 16384;
    auto s = DemucsSpectrogram::create(segment);
    ASSERT_TRUE(s.ok());
    auto& spec = s.value();
    const auto x = planar(dc::stems::test::sine(segment, 2, 440.0, 0.5));
    std::vector<f32> z(spec.spectrogram_size());
    spec.forward(x, z);
    std::vector<f32> y(2 * segment, 0.0F);
    spec.inverse_add(z, y);
    for (usize c = 0; c < 2; ++c) {
        for (usize i = 2560; i < segment - 4096; ++i) {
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
    const usize chunk = spec.chunk();
    const auto x = planar(dc::stems::test::sine(chunk, 2, 1000.0, 0.5));
    std::vector<f32> z(spec.spectrogram_size());
    spec.forward(x, z);
    // The 3 lowest bins are 0.
    EXPECT_EQ(z[0], 0.0F);
    EXPECT_EQ(z[2 * 16], 0.0F);
    std::vector<f32> y(2 * chunk);
    spec.inverse(z, y);
    for (usize c = 0; c < 2; ++c) {
        for (usize i = 2048; i < chunk - 2048; ++i) {
            ASSERT_NEAR(y[c * chunk + i], x[c * chunk + i], 1e-4) << c << " " << i;
        }
    }
}

/// The bins above dim_f are removed: a tone above dim_f does not come back.
TEST(MdxSpectrogram, RemovesBinsAboveDimF) {
    auto s = MdxSpectrogram::create(2048, 1024, 512, 16);  // dim_f 512: up to about 11 kHz.
    ASSERT_TRUE(s.ok());
    auto& spec = s.value();
    const usize chunk = spec.chunk();
    const auto x = planar(dc::stems::test::sine(chunk, 2, 16000.0, 0.5));
    std::vector<f32> z(spec.spectrogram_size());
    spec.forward(x, z);
    std::vector<f32> y(2 * chunk);
    spec.inverse(z, y);
    f64 peak = 0.0;
    for (usize i = 2048; i < chunk - 2048; ++i) {
        peak = std::max(peak, static_cast<f64>(std::abs(y[i])));
    }
    EXPECT_LT(peak, 1e-3);
}

}  // namespace
