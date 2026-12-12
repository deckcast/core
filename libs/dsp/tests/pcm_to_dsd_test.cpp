// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/dsp/dsd.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <complex>
#include <numbers>
#include <span>
#include <vector>

namespace dc::dsp {
namespace {

/// Gives the magnitude of B(z)/A(z) at a frequency in radians each sample.
f64 ntf_gain(const PcmToDsd& c, f64 w) {
    const auto b = c.ntf_numerator();
    const auto a = c.ntf_denominator();
    std::complex<f64> num = 0.0;
    std::complex<f64> den = 0.0;
    for (usize k = 0; k < b.size(); ++k) {
        const std::complex<f64> zk = std::polar(1.0, -w * static_cast<f64>(k));
        num += b[k] * zk;
        den += a[k] * zk;
    }
    return std::abs(num / den);
}

/// Gives a stereo sine at a frequency and a level (PCM full scale is 1.0).
std::vector<f32> sine(u32 rate, usize frames, f64 freq, f64 level) {
    std::vector<f32> out(frames * 2);
    for (usize i = 0; i < frames; ++i) {
        const f64 v = level * std::sin(2.0 * std::numbers::pi * freq * static_cast<f64>(i) / static_cast<f64>(rate));
        out[i * 2] = static_cast<f32>(v);
        out[i * 2 + 1] = static_cast<f32>(-v);
    }
    return out;
}

/// Converts interleaved stereo PCM to DSD bytes of each channel.
std::vector<std::vector<u8>> to_dsd(PcmToDsd& c, std::span<const f32> pcm) {
    std::vector<std::vector<u8>> out(2);
    c.process(pcm, out);
    c.finish(out);
    return out;
}

/// Gives the noise of the PCM that comes back from the DSD, in dB below PCM full scale, from frame skip to the end
/// less skip. The gain of the two filters (about -0.0003 dB) is removed first.
f64 round_trip_noise_db(const std::vector<f32>& pcm, const std::vector<std::vector<u8>>& dsd, u32 dsd_rate, u32 rate,
                        usize skip) {
    auto back = DsdToPcm::make(dsd_rate, rate, 2);
    EXPECT_TRUE(back.ok());
    std::vector<f32> out;
    const std::array<std::span<const u8>, 2> ch{dsd[0], dsd[1]};
    back.value().process(ch, out);
    back.value().finish(out);
    EXPECT_EQ(out.size(), pcm.size());
    f64 signal = 0.0;
    f64 cross = 0.0;
    for (usize i = skip * 2; i + skip * 2 < pcm.size(); ++i) {
        signal += static_cast<f64>(pcm[i]) * pcm[i];
        cross += static_cast<f64>(out[i]) * pcm[i];
    }
    const f64 gain = cross / signal;
    EXPECT_NEAR(gain, 1.0, 1e-4);
    f64 noise = 0.0;
    usize count = 0;
    for (usize i = skip * 2; i + skip * 2 < pcm.size(); ++i) {
        const f64 d = static_cast<f64>(out[i]) - gain * pcm[i];
        noise += d * d;
        ++count;
    }
    // A full-scale sine has a mean square of 1/2.
    return 10.0 * std::log10(noise / static_cast<f64>(count) / 0.5);
}

/// The converter accepts only the rates and settings it knows.
TEST(PcmToDsd, RejectsBadArguments) {
    EXPECT_FALSE(PcmToDsd::make(44'100, 2'822'400, 0).ok());
    EXPECT_FALSE(PcmToDsd::make(48'000, 2'822'400, 2).ok());
    EXPECT_FALSE(PcmToDsd::make(44'100, 44'100 * 32, 2).ok());
    EXPECT_FALSE(PcmToDsd::make(44'100, 2'822'400 * 16, 2).ok());
    EXPECT_FALSE(PcmToDsd::make(44'100, 2'822'400, 2, PcmToDsdOptions{6, 1.5}).ok());
    EXPECT_FALSE(PcmToDsd::make(44'100, 2'822'400, 2, PcmToDsdOptions{7, 3.0}).ok());
    EXPECT_TRUE(PcmToDsd::make(352'800, 2'822'400, 2).ok());
    EXPECT_TRUE(PcmToDsd::make(48'000, 3'072'000 * 2, 6).ok());
}

/// The NTF has its largest gain at the setting, a zero at DC and little gain in the audio band.
TEST(PcmToDsd, NoiseTransferFunction) {
    for (const u32 order : {5U, 7U}) {
        auto c = PcmToDsd::make(44'100, 2'822'400, 1, PcmToDsdOptions{order, 1.5});
        ASSERT_TRUE(c.ok());
        const auto b = c.value().ntf_numerator();
        const auto a = c.value().ntf_denominator();
        ASSERT_EQ(b.size(), order + 1U);
        EXPECT_EQ(b[0], 1.0);
        EXPECT_EQ(a[0], 1.0);
        EXPECT_NEAR(ntf_gain(c.value(), std::numbers::pi), 1.5, 0.01);
        EXPECT_LT(ntf_gain(c.value(), 0.0), 1e-9);
        const f64 band = 2.0 * std::numbers::pi * 20'000.0 / 2'822'400.0;
        f64 worst = 0.0;
        for (s32 i = 1; i <= 100; ++i) {
            worst = std::max(worst, ntf_gain(c.value(), band * i / 100.0));
        }
        EXPECT_LT(20.0 * std::log10(worst), order == 7 ? -80.0 : -60.0) << order;
    }
}

/// Each channel gets frames × ratio / 8 bytes, for each rate.
TEST(PcmToDsd, ByteCounts) {
    const std::vector<std::pair<u32, u32>> rates{
        {44'100, 2'822'400}, {88'200, 2'822'400}, {352'800, 2'822'400}, {44'100, 5'644'800}, {48'000, 3'072'000}};
    for (const auto& [rate, dsd] : rates) {
        auto c = PcmToDsd::make(rate, dsd, 2);
        ASSERT_TRUE(c.ok());
        const auto pcm = sine(rate, 1001, 1000.0, 0.5);
        const auto out = to_dsd(c.value(), pcm);
        EXPECT_EQ(out[0].size(), 1001U * c.value().ratio() / 8) << rate << " " << dsd;
        EXPECT_EQ(out[1].size(), out[0].size());
    }
}

/// PCM that goes to DSD and back with DsdToPcm has little noise below 20 kHz.
TEST(PcmToDsd, RoundTripNoise) {
    const u32 rate = 44'100;
    for (const f64 level : {0.01, 0.5}) {
        const auto pcm = sine(rate, 22'050, 997.0, level);
        for (const u32 order : {5U, 7U}) {
            auto c = PcmToDsd::make(rate, 2'822'400, 2, PcmToDsdOptions{order, 1.4});
            ASSERT_TRUE(c.ok());
            const f64 noise = round_trip_noise_db(pcm, to_dsd(c.value(), pcm), 2'822'400, rate, 2000);
            EXPECT_LT(noise, order == 7 ? -114.0 : -105.0) << order << " " << level;
            EXPECT_EQ(c.value().modulator_resets(), 0U);
        }
    }
    // DSD128 from 44.1 kHz, and DSD64 from 352.8 kHz.
    const auto pcm = sine(rate, 22'050, 7000.0, 0.5);
    auto c128 = PcmToDsd::make(rate, 5'644'800, 2);
    ASSERT_TRUE(c128.ok());
    EXPECT_LT(round_trip_noise_db(pcm, to_dsd(c128.value(), pcm), 5'644'800, rate, 2000), -114.0);
    const auto hi = sine(352'800, 88'200, 997.0, 0.5);
    auto c8 = PcmToDsd::make(352'800, 2'822'400, 2);
    ASSERT_TRUE(c8.ok());
    const auto dsd = to_dsd(c8.value(), hi);
    auto back = DsdToPcm::make(2'822'400, rate, 2);
    ASSERT_TRUE(back.ok());
    std::vector<f32> out;
    const std::array<std::span<const u8>, 2> ch{dsd[0], dsd[1]};
    back.value().process(ch, out);
    back.value().finish(out);
    ASSERT_EQ(out.size(), hi.size() / 8);
    f64 worst = 0.0;
    for (usize i = 2000; i + 2000 < out.size() / 2; ++i) {
        worst = std::max(worst, std::fabs(static_cast<f64>(out[i * 2]) - hi[i * 16]));
    }
    EXPECT_LT(worst, 1e-4);
}

/// Full-scale and clipped input, at low and high frequencies, keep the modulator stable.
TEST(PcmToDsd, StableAtFullScale) {
    for (const f64 level : {1.0, 1.1885, 2.0}) {
        for (const f64 freq : {50.0, 997.0, 19'000.0}) {
            auto c = PcmToDsd::make(44'100, 2'822'400, 2);
            ASSERT_TRUE(c.ok());
            (void)to_dsd(c.value(), sine(44'100, 8820, freq, level));
            EXPECT_EQ(c.value().modulator_resets(), 0U) << level << " " << freq;
        }
    }
}

/// The share of one bits follows the level: 50 % for silence, 62.5 % for a PCM level of 0.5.
TEST(PcmToDsd, BitDensity) {
    for (const auto& [level, share] : std::vector<std::pair<f32, f64>>{{0.0F, 0.5}, {0.5F, 0.625}, {-1.0F, 0.25}}) {
        auto c = PcmToDsd::make(44'100, 2'822'400, 2);
        ASSERT_TRUE(c.ok());
        const std::vector<f32> pcm(4410 * 2, level);
        const auto out = to_dsd(c.value(), pcm);
        u64 ones = 0;
        for (usize i = out[0].size() / 4; i < out[0].size() * 3 / 4; ++i) {
            ones += static_cast<u64>(std::popcount(out[0][i]));
        }
        EXPECT_NEAR(static_cast<f64>(ones) / static_cast<f64>(out[0].size() / 2 * 8), share, 0.002) << level;
    }
}

}  // namespace
}  // namespace dc::dsp
