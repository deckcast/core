// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/analysis/replaygain.hpp>

#include <deckcast/base/types.hpp>

#include <gtest/gtest.h>

#include <clocale>
#include <cmath>
#include <string>
#include <utility>

#include "analysis_test_util.hpp"

using dc::f64;

namespace {

using dc::analysis::album_replaygain;
using dc::analysis::format_replaygain_gain;
using dc::analysis::format_replaygain_peak;
using dc::analysis::replaygain_of;
using dc::analysis::track_replaygain;
using dc::dsp::LoudnessMeter;

/// Makes a meter that has measured a stereo 1 kHz sine of a level and a length.
LoudnessMeter measured(f64 dbfs, f64 seconds, bool true_peak = true) {
    dc::dsp::LoudnessOptions options;
    options.true_peak = true_peak;
    options.publish_readings = false;
    auto meter = LoudnessMeter::create(48000.0, 2, options);
    EXPECT_TRUE(meter.ok());
    const auto audio = dc::analysis::test::sine(48000, 2, 1000.0, dbfs, seconds);
    meter.value().process(audio.samples);
    return std::move(meter).value();
}

/// The gain moves the loudness to -18 LUFS. Silence has no gain.
TEST(ReplayGain, GainToReference) {
    EXPECT_DOUBLE_EQ(*replaygain_of(-23.0), 5.0);
    EXPECT_DOUBLE_EQ(*replaygain_of(-8.0), -10.0);
    EXPECT_FALSE(replaygain_of(dc::dsp::silence_lufs).has_value());
    EXPECT_FALSE(replaygain_of(std::nan("")).has_value());
}

/// The track gain comes from the integrated loudness, and the peak is the true peak.
TEST(ReplayGain, TrackGain) {
    const auto meter = measured(-23.0, 5.0);
    const auto rg = track_replaygain(meter);
    ASSERT_TRUE(rg.has_value());
    EXPECT_NEAR(rg->gain_db, 5.0, 0.1);
    EXPECT_NEAR(rg->peak, dc::analysis::test::amplitude_of(-23.0), 0.002);

    const auto silent = measured(-90.0, 2.0);
    EXPECT_FALSE(track_replaygain(silent).has_value());
}

/// The album gain comes from all tracks together, and the peak is the largest track peak.
TEST(ReplayGain, AlbumGain) {
    const auto quiet = measured(-23.0, 10.0);
    const auto loud = measured(-13.0, 10.0);
    const LoudnessMeter* tracks[] = {&quiet, &loud};
    const auto album = album_replaygain(tracks);
    ASSERT_TRUE(album.ok());
    ASSERT_TRUE(album.value().has_value());
    EXPECT_NEAR(album.value()->gain_db, -18.0 - (-13.0 + 10.0 * std::log10(1.1 / 2.0)), 0.1);
    EXPECT_NEAR(album.value()->peak, dc::analysis::test::amplitude_of(-13.0), 0.005);

    const auto silent = measured(-90.0, 2.0);
    const LoudnessMeter* only_silence[] = {&silent};
    const auto none = album_replaygain(only_silence);
    ASSERT_TRUE(none.ok());
    EXPECT_FALSE(none.value().has_value());

    const auto sample_peak_only = measured(-20.0, 1.0, false);
    const LoudnessMeter* mixed[] = {&quiet, &sample_peak_only};
    EXPECT_FALSE(album_replaygain(mixed).ok());
}

/// The tag text has two decimals and a sign for the gain, and six decimals for the peak.
TEST(ReplayGain, TagText) {
    EXPECT_EQ(format_replaygain_gain(-6.5249), "-6.52 dB");
    EXPECT_EQ(format_replaygain_gain(1.3), "+1.30 dB");
    EXPECT_EQ(format_replaygain_gain(0.0), "+0.00 dB");
    EXPECT_EQ(format_replaygain_gain(-0.001), "+0.00 dB");
    EXPECT_EQ(format_replaygain_gain(-12.006), "-12.01 dB");
    EXPECT_EQ(format_replaygain_peak(0.988525), "0.988525");
    EXPECT_EQ(format_replaygain_peak(1.0), "1.000000");
    EXPECT_EQ(format_replaygain_peak(0.0000004), "0.000000");
    EXPECT_EQ(format_replaygain_peak(1.2345678), "1.234568");
}

/// The tag text uses '.' also when the C locale uses ','.
TEST(ReplayGain, TagTextIgnoresLocale) {
    const char* previous = std::setlocale(LC_NUMERIC, nullptr);
    const std::string saved = previous != nullptr ? previous : "C";
    if (std::setlocale(LC_NUMERIC, "de_DE.UTF-8") == nullptr) {
        GTEST_SKIP() << "The de_DE.UTF-8 locale is not installed.";
    }
    EXPECT_EQ(format_replaygain_gain(-6.52), "-6.52 dB");
    EXPECT_EQ(format_replaygain_peak(0.5), "0.500000");
    std::setlocale(LC_NUMERIC, saved.c_str());
}

}  // namespace
