// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/types.hpp>
#include <deckcast/dsp/loudness.hpp>
#include <deckcast/mastering/mastering.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <vector>

using dc::f32;
using dc::f64;
using dc::u32;
using dc::usize;

namespace {

using dc::formats::PcmAudio;
using dc::mastering::MasteringReport;
using dc::mastering::MasteringSettings;

/// Makes stereo test music: two sines and noise, with a level in dBFS RMS (about).
PcmAudio music(f64 seconds, f64 level_db, u32 seed = 11) {
    PcmAudio audio;
    audio.sample_rate = 44100;
    audio.channels = 2;
    const auto frames = static_cast<usize>(seconds * 44100.0);
    const f64 amplitude = std::pow(10.0, level_db / 20.0);
    audio.samples.resize(frames * 2);
    for (usize f = 0; f < frames; ++f) {
        const f64 t = static_cast<f64>(f) / 44100.0;
        seed = seed * 1664525U + 1013904223U;
        const f64 noise = static_cast<f64>(seed >> 8U) / 8388608.0 - 1.0;
        const f64 beat = (f % 22050) < 2000 ? 4.0 : 1.0;  // A louder part twice each second, as drums.
        const f64 v = amplitude * beat *
                      (0.6 * std::sin(2.0 * std::numbers::pi * 110.0 * t) +
                       0.3 * std::sin(2.0 * std::numbers::pi * 1760.0 * t) + 0.3 * noise);
        audio.samples[f * 2] = static_cast<f32>(v);
        audio.samples[f * 2 + 1] = static_cast<f32>(0.9 * v);
    }
    return audio;
}

/// Measures the integrated loudness of audio.
f64 lufs(const PcmAudio& audio) {
    auto meter = dc::dsp::LoudnessMeter::create(audio.sample_rate, audio.channels);
    EXPECT_TRUE(meter.ok());
    meter.value().process(audio.samples);
    return meter.value().integrated_lufs();
}

/// Checks that a quiet track reaches the loudness target with peaks under the ceiling, on the 16-bit grid.
TEST(Mastering, ReachesTheLoudnessTarget) {
    const PcmAudio input = music(8.0, -30.0);
    MasteringSettings settings;
    settings.target_lufs = -14.0;
    settings.limiter.ceiling_db = -1.0;
    MasteringReport report;
    std::vector<f64> steps;
    auto out = dc::mastering::master_track(input, settings, &report, [&](f64 p) {
        steps.push_back(p);
        return true;
    });
    ASSERT_TRUE(out.ok()) << out.error().message;
    const PcmAudio& audio = out.value();
    EXPECT_EQ(audio.frames(), input.frames());
    EXPECT_EQ(audio.channels, 2);
    EXPECT_TRUE(report.target_reached);
    EXPECT_NEAR(report.output_lufs, -14.0, 0.15);
    EXPECT_NEAR(lufs(audio), report.output_lufs, 1e-9);
    EXPECT_NEAR(report.input_lufs, lufs(input), 1e-9);
    EXPECT_GT(report.gain_db, 10.0);
    EXPECT_GT(report.peak_reduction_db, 0.5);      // The drums need limiting at this loudness.
    EXPECT_LT(report.output_true_peak_db, -0.95);  // The dither adds a little.
    EXPECT_LT(report.limiter_ceiling_db, -1.0);    // The chain lowered the ceiling for the true peak.
    const auto ceiling = static_cast<f32>(std::pow(10.0, report.limiter_ceiling_db / 20.0));
    for (const f32 v : audio.samples) {
        // The noise shaping filter can move a sample by up to about 34 LSB (about 0.01 dB here).
        ASSERT_LE(std::abs(v), ceiling + 40.0F / 32768.0F);
        const f64 steps16 = static_cast<f64>(v) * 32768.0;
        ASSERT_EQ(steps16, std::round(steps16));
    }
    ASSERT_FALSE(steps.empty());
    EXPECT_TRUE(std::is_sorted(steps.begin(), steps.end()));
    EXPECT_DOUBLE_EQ(steps.back(), 1.0);
}

/// Checks that with no target, no filter and no dither, quiet audio comes out the same: the
/// delay of the limiter is removed.
TEST(Mastering, PassThroughKeepsTheAudio) {
    const PcmAudio input = music(2.0, -20.0);
    MasteringSettings settings;
    settings.high_pass_hz.reset();
    settings.target_lufs.reset();
    settings.dither_bits.reset();
    settings.limiter.ceiling_db = 0.0;
    settings.true_peak_ceiling_db.reset();
    MasteringReport report;
    auto out = dc::mastering::master_track(input, settings, &report);
    ASSERT_TRUE(out.ok());
    EXPECT_EQ(out.value().samples, input.samples);
    EXPECT_EQ(report.passes, 1);
    EXPECT_DOUBLE_EQ(report.gain_db, 0.0);
    EXPECT_NEAR(report.peak_reduction_db, 0.0, 1e-9);
}

/// Gives pass-through settings with one EQ band: no target, no high-pass, no dither, and a limiter
/// that does not act on quiet audio.
MasteringSettings eq_only(dc::mastering::EqPhase phase) {
    MasteringSettings settings;
    settings.high_pass_hz.reset();
    settings.target_lufs.reset();
    settings.dither_bits.reset();
    settings.limiter.ceiling_db = 0.0;
    settings.true_peak_ceiling_db.reset();
    settings.eq.push_back({dc::dsp::BiquadType::peaking, 1000.0, 1.0, 6.0});
    settings.eq_phase = phase;
    return settings;
}

/// Checks that linear-phase EQ keeps the timing of an impulse and has a symmetric response around
/// it, while the minimum-phase EQ does not. Both have the same gain on a sine at the band centre.
TEST(Mastering, LinearPhaseEq) {
    PcmAudio impulse;
    impulse.sample_rate = 44100;
    impulse.channels = 2;
    impulse.samples.assign(44100 * 2, 0.0F);
    const usize at = 22050;
    impulse.samples[at * 2] = 0.1F;
    impulse.samples[at * 2 + 1] = 0.1F;

    auto linear = dc::mastering::master_track(impulse, eq_only(dc::mastering::EqPhase::linear));
    ASSERT_TRUE(linear.ok());
    ASSERT_EQ(linear.value().samples.size(), impulse.samples.size());
    const auto& y = linear.value().samples;
    f64 asymmetry = 0.0;
    for (usize d = 1; d < 2000; ++d) {
        asymmetry = std::max(asymmetry, static_cast<f64>(std::abs(y[(at - d) * 2] - y[(at + d) * 2])));
    }
    EXPECT_LT(asymmetry, 1e-6);
    EXPECT_GT(y[at * 2], 0.1F);

    auto minimum = dc::mastering::master_track(impulse, eq_only(dc::mastering::EqPhase::minimum));
    ASSERT_TRUE(minimum.ok());
    EXPECT_EQ(minimum.value().samples[(at - 1) * 2], 0.0F);  // A causal filter: nothing before the impulse.
    EXPECT_NE(minimum.value().samples[(at + 1) * 2], 0.0F);

    PcmAudio tone;
    tone.sample_rate = 44100;
    tone.channels = 1;
    tone.samples.resize(44100);
    for (usize f = 0; f < tone.samples.size(); ++f) {
        tone.samples[f] =
            static_cast<f32>(0.1 * std::sin(2.0 * std::numbers::pi * 1000.0 * static_cast<f64>(f) / 44100.0));
    }
    for (const auto phase : {dc::mastering::EqPhase::linear, dc::mastering::EqPhase::minimum}) {
        auto settings = eq_only(phase);
        settings.linear_phase_taps = 4096;  // Even: the chain uses 4097.
        auto out = dc::mastering::master_track(tone, settings);
        ASSERT_TRUE(out.ok());
        f64 in_sum = 0.0;
        f64 out_sum = 0.0;
        for (usize f = 8192; f < 44100 - 8192; ++f) {
            in_sum += static_cast<f64>(tone.samples[f]) * tone.samples[f];
            out_sum += static_cast<f64>(out.value().samples[f]) * out.value().samples[f];
        }
        EXPECT_NEAR(10.0 * std::log10(out_sum / in_sum), 6.0, 0.05);
    }
}

/// Checks that an album keeps the loudness difference of its tracks, and reaches the album target.
TEST(Mastering, AlbumKeepsTrackDifferences) {
    const std::vector<PcmAudio> tracks{music(6.0, -24.0, 1), music(6.0, -30.0, 2)};
    const f64 difference = lufs(tracks[0]) - lufs(tracks[1]);
    MasteringSettings settings;
    settings.target_lufs = -16.0;
    settings.multiband = dc::dsp::MultibandSettings{};
    settings.eq.push_back({dc::dsp::BiquadType::high_shelf, 8000.0, 0.7, 1.5});
    MasteringReport report;
    auto out = dc::mastering::master_album(tracks, settings, &report);
    ASSERT_TRUE(out.ok()) << out.error().message;
    ASSERT_EQ(out.value().size(), 2U);
    EXPECT_NEAR(report.output_lufs, -16.0, 0.15);
    EXPECT_NEAR(lufs(out.value()[0]) - lufs(out.value()[1]), difference, 1.5);
}

/// Checks that a target the limiter cannot reach is reported, and that the peaks stay under the ceiling.
TEST(Mastering, ReportsAnUnreachableTarget) {
    const PcmAudio input = music(4.0, -12.0);
    MasteringSettings settings;
    settings.target_lufs = 0.0;
    settings.max_passes = 2;
    settings.dither_bits.reset();
    MasteringReport report;
    auto out = dc::mastering::master_track(input, settings, &report);
    ASSERT_TRUE(out.ok());
    EXPECT_FALSE(report.target_reached);
    EXPECT_EQ(report.passes, 2);
    const auto ceiling = static_cast<f32>(std::pow(10.0, report.limiter_ceiling_db / 20.0));
    for (const f32 v : out.value().samples) {
        ASSERT_LE(std::abs(v), ceiling + 1e-6F);
    }
}

/// Checks the refusals, silence and a cancel.
TEST(Mastering, RefusalsSilenceAndCancel) {
    MasteringSettings settings;
    PcmAudio none;
    none.channels = 0;
    EXPECT_FALSE(dc::mastering::master_track(none, settings).ok());
    EXPECT_FALSE(dc::mastering::master_album({}, settings).ok());
    std::vector<PcmAudio> mixed{music(1.0, -20.0), music(1.0, -20.0)};
    mixed[1].sample_rate = 48000;
    EXPECT_FALSE(dc::mastering::master_album(mixed, settings).ok());

    PcmAudio silence;
    silence.samples.assign(44100 * 2, 0.0F);
    MasteringReport report;
    auto quiet = dc::mastering::master_track(silence, settings, &report);
    ASSERT_TRUE(quiet.ok());
    EXPECT_DOUBLE_EQ(report.gain_db, 0.0);
    EXPECT_EQ(quiet.value().frames(), silence.frames());

    auto cancelled = dc::mastering::master_track(music(1.0, -20.0), settings, nullptr, [](f64 p) { return p < 0.3; });
    ASSERT_FALSE(cancelled.ok());
    EXPECT_EQ(cancelled.error().code, dc::ErrorCode::conflict);
}

/// Checks the HDCD output: 16-bit values with HDCD codes, and a decoder output near the float master. check_hdcd() on
/// the float master gives the same result.
TEST(Mastering, HdcdOutput) {
    const std::vector<PcmAudio> tracks{music(6.0, -30.0, 3), music(4.0, -20.0, 4)};
    MasteringSettings settings;
    settings.target_lufs = -18.0;
    settings.cd_encoding = dc::mastering::CdEncoding::hdcd;
    MasteringReport report;
    auto out = dc::mastering::master_album(tracks, settings, &report);
    ASSERT_TRUE(out.ok()) << out.error().message;
    ASSERT_TRUE(report.hdcd.has_value());
    const auto& check = *report.hdcd;
    EXPECT_TRUE(check.detected);
    EXPECT_GT(check.codes, 20U);
    EXPECT_EQ(check.decoder_errors, 0U);
    EXPECT_LT(check.max_gain_db, 0.0F);
    EXPECT_TRUE(check.peak_extend);
    EXPECT_EQ(check.clipped, 0U);
    // The 20-bit noise floor, plus the samples before the first code, the gain ramps and the steep top of the peak
    // extension curve, where one 16-bit step is about 200 steps of 20 bits.
    EXPECT_LT(check.rms_error_db, -100.0);
    EXPECT_LT(check.peak_error_db, -66.0);
    // The loudness target is for the decoder output. A player without a decoder plays the quiet master louder.
    EXPECT_NEAR(report.output_lufs, -18.0, 0.15);
    EXPECT_GT(check.undecoded_lufs, report.output_lufs + 3.0);
    for (const auto& track : out.value()) {
        for (const f32 v : track.samples) {
            ASSERT_EQ(dc::formats::int_to_float(dc::formats::float_to_int(v, 16), 16), v);
        }
    }

    settings.dither_bits.reset();
    settings.cd_encoding = dc::mastering::CdEncoding::dither;
    auto masters = dc::mastering::master_album(tracks, settings);
    ASSERT_TRUE(masters.ok());
    auto again = dc::mastering::check_hdcd(masters.value()[0], out.value()[0]);
    ASSERT_TRUE(again.ok()) << again.error().message;
    EXPECT_TRUE(again.value().detected);
    EXPECT_LT(again.value().rms_error_db, -100.0);
    EXPECT_EQ(again.value().codes, 0U);
}

/// Checks the HDCD refusals: no 16-bit output, more than two channels, and a check of audio that does not match.
TEST(Mastering, HdcdRefusals) {
    MasteringSettings settings;
    settings.cd_encoding = dc::mastering::CdEncoding::hdcd;
    settings.dither_bits = 24;
    EXPECT_EQ(dc::mastering::master_track(music(1.0, -20.0), settings).error().code, dc::ErrorCode::invalid_argument);
    settings.dither_bits = 16;
    PcmAudio six;
    six.channels = 6;
    six.samples.assign(44100 * 6, 0.0F);
    EXPECT_EQ(dc::mastering::master_track(six, settings).error().code, dc::ErrorCode::invalid_argument);
    EXPECT_EQ(dc::mastering::check_hdcd(music(1.0, -20.0), music(2.0, -20.0)).error().code,
              dc::ErrorCode::invalid_argument);
    EXPECT_EQ(dc::mastering::check_hdcd(six, six).error().code, dc::ErrorCode::invalid_argument);
}

}  // namespace
