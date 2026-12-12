// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/dsp/dsd_edit.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <span>
#include <vector>

namespace dc::dsp {
namespace {

/// The PCM samples of one SACD frame at 44.1 kHz.
constexpr usize kFramePcm = 588;

/// Makes stereo DSD from a 997 Hz sine at a PCM level, for a number of SACD frames.
std::vector<std::vector<u8>> make_dsd(u32 dsd_rate, u64 frames, f64 level) {
    const usize samples = static_cast<usize>(frames) * kFramePcm;
    std::vector<f32> pcm(samples * 2);
    for (usize i = 0; i < samples; ++i) {
        const f64 v = level * std::sin(2.0 * std::numbers::pi * 997.0 * static_cast<f64>(i) / 44'100.0);
        pcm[i * 2] = static_cast<f32>(v);
        pcm[i * 2 + 1] = static_cast<f32>(-v);
    }
    auto c = PcmToDsd::make(44'100, dsd_rate, 2);
    EXPECT_TRUE(c.ok());
    std::vector<std::vector<u8>> out(2);
    c.value().process(pcm, out);
    c.value().finish(out);
    return out;
}

/// Converts stereo DSD to 44.1 kHz PCM.
std::vector<f32> decode(const std::vector<std::vector<u8>>& dsd, u32 dsd_rate) {
    auto d = DsdToPcm::make(dsd_rate, 44'100, 2);
    EXPECT_TRUE(d.ok());
    std::vector<f32> out;
    const std::array<std::span<const u8>, 2> ch{dsd[0], dsd[1]};
    d.value().process(ch, out);
    d.value().finish(out);
    return out;
}

/// Gives the largest difference between want × a(i) and b(i) for the PCM frames from first to end.
f64 max_difference(const std::vector<f32>& a, const std::vector<f32>& b, usize first, usize end, f64 want = 1.0) {
    f64 worst = 0.0;
    for (usize i = first * 2; i < end * 2; ++i) {
        worst = std::max(worst, std::fabs(want * static_cast<f64>(a[i]) - static_cast<f64>(b[i])));
    }
    return worst;
}

/// The largest error that a join may add: below the step of 16-bit audio.
constexpr f64 kJoinLimit = 3e-5;

/// An edit that does not change the DXD keeps the bits before the range and after the join, and the audio.
TEST(DsdEdit, NoChangeKeepsTheAudio) {
    const u32 rate = 2'822'400;
    auto dsd = make_dsd(rate, 120, 0.5);
    const auto before = dsd;
    const auto pcm_before = decode(before, rate);
    u64 seen = 0;
    auto r =
        process_dsd_region(dsd, rate, DsdFrameRange{50, 10}, [&](std::span<f32> block, usize n, u64 offset, u32 dxd) {
            EXPECT_EQ(offset, seen);
            EXPECT_EQ(n, 2U);
            EXPECT_EQ(dxd, 352'800U);
            seen += block.size() / n;
        });
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_EQ(seen, 10U * 4704);
    EXPECT_EQ(r.value().bytes_changed, 10U * 4704);
    EXPECT_EQ(r.value().modulator_resets, 0U);
    // The join after the range is in the second frame after it, so up to two frames after the range get new bits.
    EXPECT_GT(r.value().join_bits, 0U);
    EXPECT_LE(r.value().join_bits, 2U * 2 * 4704 * 8);
    EXPECT_LT(r.value().join_error, kJoinLimit);
    for (usize c = 0; c < 2; ++c) {
        EXPECT_TRUE(std::equal(dsd[c].begin(), dsd[c].begin() + 50 * 4704, before[c].begin()));
        EXPECT_TRUE(std::equal(dsd[c].begin() + 62 * 4704, dsd[c].end(), before[c].begin() + 62 * 4704));
        EXPECT_FALSE(std::equal(dsd[c].begin() + 50 * 4704, dsd[c].begin() + 60 * 4704, before[c].begin() + 50 * 4704));
    }
    // The joins add only noise below the 16-bit step.
    const auto pcm_after = decode(dsd, rate);
    EXPECT_LT(max_difference(pcm_before, pcm_after, 40 * kFramePcm, 70 * kFramePcm), kJoinLimit);
    EXPECT_LT(max_difference(pcm_before, pcm_after, 50 * kFramePcm, 60 * kFramePcm), 1e-5);
}

/// A gain changes the level of the range, and the audio outside it stays the same.
TEST(DsdEdit, GainChangesOnlyTheRange) {
    for (const u32 rate : {2'822'400U, 5'644'800U}) {
        auto dsd = make_dsd(rate, 120, 0.5);
        const auto pcm_before = decode(dsd, rate);
        auto r = apply_dsd_gain(dsd, rate, DsdFrameRange{40, 60}, -6.0F);
        ASSERT_TRUE(r.ok()) << r.error().message;
        const auto pcm_after = decode(dsd, rate);
        const f64 g = std::pow(10.0, -6.0 / 20.0);
        EXPECT_LT(r.value().join_error, kJoinLimit) << rate;
        EXPECT_LT(max_difference(pcm_before, pcm_after, 41 * kFramePcm, 99 * kFramePcm, g), 1e-5) << rate;
        EXPECT_LT(max_difference(pcm_before, pcm_after, 2 * kFramePcm, 39 * kFramePcm), 1e-5) << rate;
        EXPECT_LT(max_difference(pcm_before, pcm_after, 101 * kFramePcm, 118 * kFramePcm), kJoinLimit) << rate;
    }
}

/// A fade-out to the end of the audio follows its curve and ends in silence.
TEST(DsdEdit, FadeOutToTheEnd) {
    const u32 rate = 2'822'400;
    auto dsd = make_dsd(rate, 90, 0.5);
    const auto pcm_before = decode(dsd, rate);
    auto r = apply_dsd_fade(dsd, rate, DsdFrameRange{30, 60}, FadeCurve::linear, false);
    ASSERT_TRUE(r.ok()) << r.error().message;
    const auto pcm_after = decode(dsd, rate);
    // Check each PCM sample of the fade against the gain of the curve at its place.
    f64 worst = 0.0;
    const f64 length = 60.0 * kFramePcm;
    for (usize i = 31 * kFramePcm; i < 89 * kFramePcm; ++i) {
        const f64 t = (static_cast<f64>(i) - 30.0 * kFramePcm) / length;
        worst = std::max(worst, std::fabs((1.0 - t) * pcm_before[i * 2] - pcm_after[i * 2]));
    }
    EXPECT_LT(worst, 1e-4);
    EXPECT_LT(max_difference(pcm_before, pcm_after, 0, 29 * kFramePcm), 1e-5);
    // The fade-in from the start works the same way.
    auto in = make_dsd(rate, 30, 0.5);
    ASSERT_TRUE(apply_dsd_fade(in, rate, DsdFrameRange{0, 10}, FadeCurve::equal_power, true).ok());
}

/// Bad ranges and channels give errors.
TEST(DsdEdit, RejectsBadArguments) {
    auto dsd = make_dsd(2'822'400, 10, 0.1);
    EXPECT_FALSE(apply_dsd_gain(dsd, 2'822'400, DsdFrameRange{5, 6}, 0.0F).ok());
    EXPECT_FALSE(apply_dsd_gain(dsd, 2'822'400, DsdFrameRange{5, 0}, 0.0F).ok());
    EXPECT_FALSE(apply_dsd_gain(dsd, 44'100, DsdFrameRange{0, 1}, 0.0F).ok());
    std::vector<std::vector<u8>> none;
    EXPECT_FALSE(apply_dsd_gain(none, 2'822'400, DsdFrameRange{0, 1}, 0.0F).ok());
    dsd[1].pop_back();
    EXPECT_FALSE(apply_dsd_gain(dsd, 2'822'400, DsdFrameRange{0, 1}, 0.0F).ok());
}

}  // namespace
}  // namespace dc::dsp
