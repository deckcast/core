// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/analysis/vocals.hpp>

#include <gtest/gtest.h>

#include <cmath>
#include <numbers>
#include <span>
#include <vector>

#include "song.hpp"

namespace {

using dc::analysis::vocal_activity_from_stem;
using dc::analysis::vocal_level;
using dc::analysis::VocalActivity;
using dc::analysis::VocalAnalyzer;
using dc::analysis::test::add_voice_note;

constexpr double rate = 44100.0;

/// Gives the vocal activity of mono audio.
VocalActivity analyse(const std::vector<float>& mono) {
    VocalAnalyzer analyzer(rate, 1);
    const std::span<const float> all(mono);
    for (std::size_t at = 0; at < all.size(); at += 4096) {
        analyzer.add(all.subspan(at, std::min<std::size_t>(4096, all.size() - at)));
    }
    return analyzer.finish();
}

/// Makes 8 s of a sung melody.
std::vector<float> voice() {
    std::vector<float> out(static_cast<std::size_t>(8.0 * rate), 0.0F);
    const double notes[] = {220.0, 247.0, 262.0, 294.0, 330.0, 294.0, 262.0, 247.0};
    for (int i = 0; i < 8; ++i) {
        add_voice_note(out, rate, i * 1.0, 0.95, notes[i], i % 2 == 1 ? -120.0 : 0.0);
    }
    return out;
}

/// Makes 8 s of a held chord with harmonics (a synth pad), with a new chord each 2 s.
std::vector<float> pad() {
    std::vector<float> out(static_cast<std::size_t>(8.0 * rate), 0.0F);
    const double roots[] = {220.0, 196.0, 175.0, 196.0};
    for (std::size_t i = 0; i < out.size(); ++i) {
        const double t = static_cast<double>(i) / rate;
        const double root = roots[static_cast<std::size_t>(t / 2.0) % 4];
        double v = 0.0;
        for (int h = 1; h <= 6; ++h) {
            v += std::sin(2.0 * std::numbers::pi * root * h * t) / h;
        }
        out[i] = static_cast<float>(0.2 * v);
    }
    return out;
}

/// A voice gets a high activity. A held chord, noise and silence get a low activity.
TEST(Vocals, VoiceAndInstruments) {
    const auto v = analyse(voice());
    EXPECT_GT(v.values_per_second, 40.0);  // A hop of about 21 ms.
    EXPECT_LT(v.values_per_second, 50.0);
    EXPECT_GT(vocal_level(v, 1.0, 7.0), 0.5F);

    const auto p = analyse(pad());
    EXPECT_LT(vocal_level(p, 1.0, 7.0), 0.2F);

    std::vector<float> hiss(static_cast<std::size_t>(8.0 * rate));
    std::uint32_t seed = 1U;
    for (float& s : hiss) {
        s = 0.2F * dc::analysis::test::noise(seed);
    }
    EXPECT_LT(vocal_level(analyse(hiss), 1.0, 7.0), 0.2F);

    const auto quiet = analyse(std::vector<float>(static_cast<std::size_t>(4.0 * rate), 0.0F));
    EXPECT_FLOAT_EQ(vocal_level(quiet, 0.0, 4.0), 0.0F);
}

/// The voice on top of a pad still gets a high activity, and the pad alone does not.
TEST(Vocals, VoiceInAMix) {
    auto mix = pad();
    const auto sung = voice();
    for (std::size_t i = static_cast<std::size_t>(4.0 * rate); i < mix.size(); ++i) {
        mix[i] += sung[i - static_cast<std::size_t>(4.0 * rate)];
    }
    const auto v = analyse(mix);
    EXPECT_LT(vocal_level(v, 0.5, 3.5), 0.2F);
    EXPECT_GT(vocal_level(v, 4.5, 7.5), 0.4F);
}

/// The stem activity follows the level of the vocal stem.
TEST(Vocals, FromStem) {
    std::vector<float> stem(static_cast<std::size_t>(2.0 * rate) * 2, 0.0F);
    for (std::size_t f = static_cast<std::size_t>(rate); f < stem.size() / 2; ++f) {
        stem[2 * f] = stem[2 * f + 1] = 0.1F * static_cast<float>(std::sin(0.05 * static_cast<double>(f)));
    }
    const auto v = vocal_activity_from_stem(stem, rate, 2);
    EXPECT_DOUBLE_EQ(v.values_per_second, 50.0);
    EXPECT_EQ(v.values.size(), 100U);
    EXPECT_FLOAT_EQ(vocal_level(v, 0.0, 0.9), 0.0F);
    EXPECT_FLOAT_EQ(vocal_level(v, 1.1, 2.0), 1.0F);
    EXPECT_TRUE(vocal_activity_from_stem(stem, 0.0, 2).values.empty());
}

/// vocal_level() uses the 90th percentile and ignores ranges outside the curve.
TEST(Vocals, Level) {
    VocalActivity a;
    a.values_per_second = 10.0;
    a.values.assign(100, 0.0F);
    for (std::size_t i = 50; i < 55; ++i) {
        a.values[i] = 1.0F;  // 0.5 s of vocals in 10 s.
    }
    EXPECT_FLOAT_EQ(vocal_level(a, 0.0, 10.0), 0.0F);
    EXPECT_FLOAT_EQ(vocal_level(a, 4.0, 6.0), 1.0F);
    EXPECT_FLOAT_EQ(vocal_level(a, 20.0, 30.0), 0.0F);
    EXPECT_FLOAT_EQ(vocal_level(a, 6.0, 4.0), 0.0F);
}

}  // namespace
