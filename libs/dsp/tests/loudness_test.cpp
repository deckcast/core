// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/dsp/loudness.hpp>

#include <deckcast/base/types.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <utility>
#include <vector>

#include "test_signals.hpp"

using dc::f32;
using dc::f64;
using dc::u64;
using dc::usize;

namespace {

using dc::dsp::LoudnessChannel;
using dc::dsp::LoudnessMeter;
using dc::dsp::LoudnessOptions;
using dc::dsp::silence_lufs;

constexpr f64 sr = 48000.0;

/// Gives the linear amplitude of a level in dBFS.
f32 amplitude_of(f64 dbfs) {
    return static_cast<f32>(std::pow(10.0, dbfs / 20.0));
}

/// Gives options for an analysis meter: no published readings, so the tests run quickly.
LoudnessOptions analysis() {
    LoudnessOptions options;
    options.publish_readings = false;
    return options;
}

/// Makes a meter and stops the test when it fails.
LoudnessMeter make_meter(usize channels, const LoudnessOptions& options = analysis()) {
    auto meter = LoudnessMeter::create(sr, channels, options);
    EXPECT_TRUE(meter.ok());
    return std::move(meter).value();
}

/// Feeds a 1 kHz sine of a level and a length to a meter, in blocks of 1024 frames.
void feed_sine(LoudnessMeter& meter, f64 dbfs, f64 seconds, usize channels = 2) {
    const auto frames = static_cast<usize>(seconds * sr);
    const auto audio = dc::dsp::test::sine(sr, 1000.0, frames, channels, amplitude_of(dbfs));
    const std::span<const f32> all(audio);
    for (usize at = 0; at < all.size(); at += 1024 * channels) {
        meter.process(all.subspan(at, std::min<usize>(1024 * channels, all.size() - at)));
    }
}

/// EBU Tech 3341, test 1: a stereo 1 kHz sine at -23 dBFS is -23.0 LUFS.
TEST(Loudness, SineAtMinus23IsMinus23Lufs) {
    auto meter = make_meter(2);
    feed_sine(meter, -23.0, 20.0);
    EXPECT_NEAR(meter.integrated_lufs(), -23.0, 0.1);
    EXPECT_NEAR(meter.momentary_lufs(), -23.0, 0.1);
    EXPECT_NEAR(meter.short_term_lufs(), -23.0, 0.1);
    EXPECT_EQ(meter.frames(), static_cast<u64>(20.0 * sr));
}

/// EBU Tech 3341, test 3: the relative gate removes the quiet parts before and after.
TEST(Loudness, RelativeGateRemovesQuietParts) {
    auto meter = make_meter(2);
    feed_sine(meter, -36.0, 10.0);
    feed_sine(meter, -23.0, 60.0);
    feed_sine(meter, -36.0, 10.0);
    EXPECT_NEAR(meter.integrated_lufs(), -23.0, 0.1);
}

/// Audio below the absolute gate (-70 LUFS) is silence.
TEST(Loudness, BelowAbsoluteGateIsSilence) {
    auto meter = make_meter(2);
    feed_sine(meter, -75.0, 5.0);
    EXPECT_EQ(meter.integrated_lufs(), silence_lufs);

    auto empty = make_meter(2);
    EXPECT_EQ(empty.integrated_lufs(), silence_lufs);
    EXPECT_EQ(empty.true_peak(), 0.0);
}

/// EBU Tech 3342, test 1: 20 s at -20 dBFS and 20 s at -30 dBFS give a loudness range of 10 LU.
TEST(Loudness, LoudnessRange) {
    auto meter = make_meter(2);
    feed_sine(meter, -20.0, 20.0);
    feed_sine(meter, -30.0, 20.0);
    EXPECT_NEAR(meter.loudness_range_lu(), 10.0, 1.0);

    auto short_audio = make_meter(2);
    feed_sine(short_audio, -20.0, 1.0);
    EXPECT_EQ(short_audio.loudness_range_lu(), 0.0);
}

/// A sine at a quarter of the sample rate, sampled at 45 degrees, has sample peaks of 0.707
/// but a true peak of 1.0.
TEST(Loudness, TruePeakFindsPeakBetweenSamples) {
    constexpr usize frames = 48000;
    std::vector<f32> audio(frames * 2);
    for (usize f = 0; f < frames; ++f) {
        const f64 phase = std::numbers::pi / 4.0 + std::numbers::pi / 2.0 * static_cast<f64>(f);
        audio[f * 2] = audio[f * 2 + 1] = static_cast<f32>(std::sin(phase));
    }
    auto meter = make_meter(2);
    meter.process(audio);
    EXPECT_NEAR(meter.sample_peak(), std::sqrt(0.5), 1e-4);
    EXPECT_NEAR(meter.true_peak(), 1.0, 0.03);
    EXPECT_TRUE(meter.measures_true_peak());

    LoudnessOptions no_true_peak = analysis();
    no_true_peak.true_peak = false;
    auto sample_only = make_meter(2, no_true_peak);
    sample_only.process(audio);
    EXPECT_FALSE(sample_only.measures_true_peak());
    EXPECT_NEAR(sample_only.true_peak(), std::sqrt(0.5), 1e-4);
}

/// A mono channel counts once by default and twice (+3 dB) as dual mono.
TEST(Loudness, MonoAndDualMono) {
    auto mono = make_meter(1);
    feed_sine(mono, -23.0, 10.0, 1);
    EXPECT_NEAR(mono.integrated_lufs(), -26.0, 0.1);

    LoudnessOptions dual = analysis();
    dual.dual_mono = true;
    auto dual_mono = make_meter(1, dual);
    feed_sine(dual_mono, -23.0, 10.0, 1);
    EXPECT_NEAR(dual_mono.integrated_lufs(), -23.0, 0.1);
}

/// With 6 channels the fourth channel is LFE, and the meter does not measure it.
TEST(Loudness, SixChannelLayoutIgnoresLfe) {
    constexpr usize frames = 5 * 48000;
    const auto sine = dc::dsp::test::sine(sr, 1000.0, frames, 1, amplitude_of(-10.0));
    std::vector<f32> audio(frames * 6, 0.0F);
    for (usize f = 0; f < frames; ++f) {
        audio[f * 6 + 3] = sine[f];
    }
    auto meter = make_meter(6);
    meter.process(audio);
    EXPECT_EQ(meter.integrated_lufs(), silence_lufs);

    LoudnessOptions custom = analysis();
    custom.layout = {LoudnessChannel::left,   LoudnessChannel::right,         LoudnessChannel::center,
                     LoudnessChannel::center, LoudnessChannel::left_surround, LoudnessChannel::right_surround};
    auto measured = make_meter(6, custom);
    measured.process(audio);
    EXPECT_NEAR(measured.integrated_lufs(), -13.0, 0.1);
}

/// create() refuses settings that are not valid.
TEST(Loudness, CreateRefusesBadSettings) {
    EXPECT_FALSE(LoudnessMeter::create(0.0, 2).ok());
    EXPECT_FALSE(LoudnessMeter::create(44100.5, 2).ok());
    EXPECT_FALSE(LoudnessMeter::create(sr, 0).ok());
    LoudnessOptions wrong_layout;
    wrong_layout.layout = {LoudnessChannel::left};
    const auto bad = LoudnessMeter::create(sr, 2, wrong_layout);
    ASSERT_FALSE(bad.ok());
    EXPECT_EQ(bad.error().code, dc::ErrorCode::invalid_argument);
}

/// reading() gives the values that process() published, 10 times each second.
TEST(Loudness, ReadingIsPublished) {
    auto meter = make_meter(2, LoudnessOptions{});
    EXPECT_EQ(meter.reading().integrated_lufs, silence_lufs);
    feed_sine(meter, -23.0, 0.05);
    EXPECT_EQ(meter.reading().integrated_lufs, silence_lufs);  // Less than 100 ms: nothing published.
    feed_sine(meter, -23.0, 4.0);
    const auto r = meter.reading();
    EXPECT_NEAR(r.momentary_lufs, -23.0, 0.2);
    EXPECT_NEAR(r.short_term_lufs, -23.0, 0.5);
    EXPECT_NEAR(r.integrated_lufs, -23.0, 0.2);
    EXPECT_NEAR(r.true_peak, amplitude_of(-23.0), 0.01);

    auto quiet = make_meter(2);
    feed_sine(quiet, -23.0, 1.0);
    EXPECT_EQ(quiet.reading().integrated_lufs, silence_lufs);
}

/// reset() starts a new measurement.
TEST(Loudness, ResetClears) {
    auto meter = make_meter(2, LoudnessOptions{});
    feed_sine(meter, -10.0, 2.0);
    ASSERT_TRUE(meter.reset().ok());
    EXPECT_EQ(meter.frames(), 0U);
    EXPECT_EQ(meter.integrated_lufs(), silence_lufs);
    EXPECT_EQ(meter.reading().integrated_lufs, silence_lufs);
    feed_sine(meter, -23.0, 5.0);
    EXPECT_NEAR(meter.integrated_lufs(), -23.0, 0.1);
}

/// The loudness of several meters together is the gated loudness of all their blocks.
TEST(Loudness, IntegratedOfSeveralMeters) {
    auto quiet = make_meter(2);
    feed_sine(quiet, -23.0, 10.0);
    auto loud = make_meter(2);
    feed_sine(loud, -13.0, 10.0);
    const LoudnessMeter* both[] = {&quiet, &loud};
    const auto album = LoudnessMeter::integrated_lufs(both);
    ASSERT_TRUE(album.ok());
    EXPECT_NEAR(album.value(), -13.0 + 10.0 * std::log10(1.1 / 2.0), 0.1);

    LoudnessOptions no_true_peak = analysis();
    no_true_peak.true_peak = false;
    auto other = make_meter(2, no_true_peak);
    const LoudnessMeter* mixed[] = {&quiet, &other};
    EXPECT_FALSE(LoudnessMeter::integrated_lufs(mixed).ok());
    const LoudnessMeter* with_null[] = {&quiet, nullptr};
    EXPECT_FALSE(LoudnessMeter::integrated_lufs(with_null).ok());
}

/// A moved meter keeps its measurement.
TEST(Loudness, MoveKeepsMeasurement) {
    auto meter = make_meter(2);
    feed_sine(meter, -23.0, 5.0);
    LoudnessMeter moved = std::move(meter);
    EXPECT_NEAR(moved.integrated_lufs(), -23.0, 0.1);
    EXPECT_EQ(moved.channels(), 2U);
    EXPECT_EQ(moved.sample_rate(), sr);
}

}  // namespace
