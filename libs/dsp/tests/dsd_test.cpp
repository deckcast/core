// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/dsp/dsd.hpp>

#include <gtest/gtest.h>

#include <cmath>
#include <numbers>
#include <vector>

#include "test_signals.hpp"

namespace {

using dc::f32;
using dc::f64;
using dc::s32;
using dc::u32;
using dc::u8;
using dc::usize;
using dc::dsp::DsdToPcm;

constexpr u32 kDsd64 = 2'822'400;

/// Makes DSD bytes of a sine with a second-order sigma-delta modulator. The first sample is in bit 7. Amplitude 0.5 is
/// SACD 0 dB.
std::vector<u8> dsd_sine(u32 rate, f64 freq_hz, f64 amplitude, usize bytes) {
    std::vector<u8> out(bytes, 0);
    f64 i1 = 0.0;
    f64 i2 = 0.0;
    f64 y = 1.0;
    for (usize n = 0; n < bytes * 8; ++n) {
        const f64 x = amplitude * std::sin(2.0 * std::numbers::pi * freq_hz * static_cast<f64>(n) / rate);
        i1 += x - y;
        i2 += i1 - y;
        y = i2 >= 0.0 ? 1.0 : -1.0;
        if (y > 0.0) {
            out[n / 8] = static_cast<u8>(out[n / 8] | (0x80U >> (n % 8)));
        }
    }
    return out;
}

/// Converts one channel of DSD bytes in one call, with finish().
std::vector<f32> convert(DsdToPcm& c, const std::vector<u8>& bytes) {
    std::vector<f32> out;
    const std::span<const u8> one[] = {bytes};
    c.process(one, out);
    c.finish(out);
    return out;
}

/// Gives the largest difference from a sine of the given amplitude, for frames from..to.
f64 max_error(const std::vector<f32>& pcm, f64 rate, f64 freq_hz, f64 amplitude, usize from, usize to) {
    f64 worst = 0.0;
    for (usize n = from; n < to; ++n) {
        const f64 want = amplitude * std::sin(2.0 * std::numbers::pi * freq_hz * static_cast<f64>(n) / rate);
        worst = std::max(worst, std::abs(pcm[n] - want));
    }
    return worst;
}

/// Checks that make() takes the DSD and PCM rates of one family and refuses others.
TEST(DsdToPcm, MakeChecksTheRates) {
    EXPECT_TRUE(DsdToPcm::make(kDsd64, 44'100, 2).ok());
    EXPECT_TRUE(DsdToPcm::make(kDsd64 * 4, 176'400, 2).ok());
    EXPECT_TRUE(DsdToPcm::make(3'072'000 * 2, 96'000, 6).ok());
    EXPECT_FALSE(DsdToPcm::make(kDsd64, 48'000, 2).ok());
    EXPECT_FALSE(DsdToPcm::make(kDsd64 * 3, 44'100, 2).ok());
    EXPECT_FALSE(DsdToPcm::make(kDsd64, 22'050, 2).ok());
    EXPECT_FALSE(DsdToPcm::make(1'000'000, 44'100, 2).ok());
    EXPECT_FALSE(DsdToPcm::make(kDsd64, 44'100, 0).ok());
    auto c = DsdToPcm::make(kDsd64, 44'100, 2);
    ASSERT_TRUE(c.ok());
    EXPECT_EQ(c.value().ratio(), 64U);
    EXPECT_EQ(c.value().channels(), 2U);
}

/// Checks the level and the time of a 1 kHz sine against the ideal sine.
TEST(DsdToPcm, OneKilohertzHasTheLevelAndNoDelay) {
    auto c = DsdToPcm::make(kDsd64, 44'100, 1);
    ASSERT_TRUE(c.ok());
    // SACD 0 dB is 50 % modulation; the +6 dB gain makes it PCM full scale. -6 dB here gives 0.5.
    const auto pcm = convert(c.value(), dsd_sine(kDsd64, 1000.0, 0.25, 44'100 * 8));
    ASSERT_EQ(pcm.size(), 44'100U);
    EXPECT_LT(max_error(pcm, 44'100.0, 1000.0, 0.5, 1000, 43'000), 0.01);
}

/// Checks that a 20 kHz sine keeps its level.
TEST(DsdToPcm, TwentyKilohertzIsFlat) {
    auto c = DsdToPcm::make(kDsd64, 44'100, 1);
    ASSERT_TRUE(c.ok());
    const auto pcm = convert(c.value(), dsd_sine(kDsd64, 20'000.0, 0.25, 44'100 * 8));
    const f64 db = dc::dsp::test::channel_rms_db(std::vector<float>(pcm.begin() + 1000, pcm.end() - 1000), 1, 0, 0);
    // A sine of amplitude 0.5 has an RMS level of -9.03 dB.
    EXPECT_NEAR(db, 20.0 * std::log10(0.5 / std::sqrt(2.0)), 0.5);
}

/// Checks that a 24 kHz sine does not alias into the 44.1 kHz output.
TEST(DsdToPcm, AboveNyquistIsRemoved) {
    auto c = DsdToPcm::make(kDsd64, 44'100, 1);
    ASSERT_TRUE(c.ok());
    // 24 kHz would alias to 20.1 kHz.
    const auto pcm = convert(c.value(), dsd_sine(kDsd64, 24'000.0, 0.25, 44'100 * 8));
    const f64 db = dc::dsp::test::channel_rms_db(std::vector<float>(pcm.begin() + 1000, pcm.end() - 1000), 1, 0, 0);
    EXPECT_LT(db, -70.0);
}

/// Checks that DSD silence gives PCM zeros and the correct frame count.
TEST(DsdToPcm, SilenceGivesZero) {
    auto c = DsdToPcm::make(kDsd64 * 2, 88'200, 2);
    ASSERT_TRUE(c.ok());
    const std::vector<u8> silence(20'000, 0x69);
    const std::span<const u8> both[] = {silence, silence};
    std::vector<f32> out;
    c.value().process(both, out);
    c.value().finish(out);
    ASSERT_EQ(out.size(), 2U * 20'000 * 8 / 64);  // DSD128 to 88.2 kHz is 64:1.
    for (const f32 v : out) {
        EXPECT_LT(std::abs(v), 1e-4F);
    }
}

/// Checks that small blocks and a reset give the same output as one call.
TEST(DsdToPcm, BlocksGiveTheSameOutputAsOneCall) {
    const auto bytes = dsd_sine(kDsd64, 3000.0, 0.3, 20'001);
    auto a = DsdToPcm::make(kDsd64, 44'100, 1);
    auto b = DsdToPcm::make(kDsd64, 44'100, 1);
    ASSERT_TRUE(a.ok());
    ASSERT_TRUE(b.ok());
    const auto whole = convert(a.value(), bytes);
    std::vector<f32> parts;
    for (usize at = 0; at < bytes.size(); at += 333) {
        const std::span<const u8> one[] = {
            std::span<const u8>(bytes).subspan(at, std::min<usize>(333, bytes.size() - at))};
        b.value().process(one, parts);
    }
    b.value().finish(parts);
    // 20001 bytes are 160008 samples: 2500.125 frames, so 2501.
    EXPECT_EQ(whole.size(), 2501U);
    EXPECT_EQ(parts, whole);
    // After a reset, the converter gives the same output again.
    a.value().reset();
    EXPECT_EQ(convert(a.value(), bytes), whole);
}

/// Checks that DoP packing puts the markers and bytes in place, and that unpacking gives the bytes back.
TEST(Dop, PackAndUnpackRoundTrip) {
    const std::vector<u8> left = {1, 2, 3, 4, 5, 6};
    const std::vector<u8> right = {0xF1, 0xF2, 0xF3, 0xF4, 0xF5, 0xF6};
    const std::span<const u8> both[] = {left, right};
    std::vector<s32> samples(6);
    bool marker_high = false;
    ASSERT_EQ(dc::dsp::dop_pack(both, samples, marker_high), 3U);
    EXPECT_TRUE(marker_high);
    EXPECT_EQ(samples[0], 0x050102);
    EXPECT_EQ(samples[3], static_cast<s32>(0xFFFAF3F4U));
    std::vector<std::vector<u8>> back(2);
    ASSERT_TRUE(dc::dsp::dop_unpack(samples, back).ok());
    EXPECT_EQ(back[0], left);
    EXPECT_EQ(back[1], right);
}

/// Checks that unpacking refuses PCM without markers and part frames.
TEST(Dop, UnpackRefusesPcm) {
    const std::vector<s32> pcm = {0x123456, 0x050000};
    std::vector<std::vector<u8>> back(2);
    EXPECT_EQ(dc::dsp::dop_unpack(pcm, back).error().code, dc::ErrorCode::parse);
    const std::vector<s32> odd = {0x050000};
    EXPECT_EQ(dc::dsp::dop_unpack(odd, back).error().code, dc::ErrorCode::invalid_argument);
}

}  // namespace
