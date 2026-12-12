// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/analysis/vocals.hpp>

#include <deckcast/base/types.hpp>

#include <gtest/gtest.h>

#include <cmath>
#include <numbers>
#include <span>
#include <vector>

#include "song.hpp"

using dc::f32;
using dc::f64;
using dc::u32;
using dc::usize;

namespace {

using dc::analysis::vocal_activity_from_stem;
using dc::analysis::vocal_level;
using dc::analysis::VocalActivity;
using dc::analysis::VocalAnalyzer;
using dc::analysis::test::add_voice_note;

constexpr f64 rate = 44100.0;

/// Gives the vocal activity of mono audio.
VocalActivity analyse(const std::vector<f32>& mono) {
    VocalAnalyzer analyzer(rate, 1);
    const std::span<const f32> all(mono);
    for (usize at = 0; at < all.size(); at += 4096) {
        analyzer.add(all.subspan(at, std::min<usize>(4096, all.size() - at)));
    }
    return analyzer.finish();
}

/// Makes 8 s of a sung melody.
std::vector<f32> voice() {
    std::vector<f32> out(static_cast<usize>(8.0 * rate), 0.0F);
    const f64 notes[] = {220.0, 247.0, 262.0, 294.0, 330.0, 294.0, 262.0, 247.0};
    for (int i = 0; i < 8; ++i) {
        add_voice_note(out, rate, i * 1.0, 0.95, notes[i], i % 2 == 1 ? -120.0 : 0.0);
    }
    return out;
}

/// Makes 8 s of a held chord with harmonics (a synth pad), with a new chord each 2 s.
std::vector<f32> pad() {
    std::vector<f32> out(static_cast<usize>(8.0 * rate), 0.0F);
    const f64 roots[] = {220.0, 196.0, 175.0, 196.0};
    for (usize i = 0; i < out.size(); ++i) {
        const f64 t = static_cast<f64>(i) / rate;
        const f64 root = roots[static_cast<usize>(t / 2.0) % 4];
        f64 v = 0.0;
        for (int h = 1; h <= 6; ++h) {
            v += std::sin(2.0 * std::numbers::pi * root * h * t) / h;
        }
        out[i] = static_cast<f32>(0.2 * v);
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

    std::vector<f32> hiss(static_cast<usize>(8.0 * rate));
    u32 seed = 1U;
    for (f32& s : hiss) {
        s = 0.2F * dc::analysis::test::noise(seed);
    }
    EXPECT_LT(vocal_level(analyse(hiss), 1.0, 7.0), 0.2F);

    const auto quiet = analyse(std::vector<f32>(static_cast<usize>(4.0 * rate), 0.0F));
    EXPECT_FLOAT_EQ(vocal_level(quiet, 0.0, 4.0), 0.0F);
}

/// The voice on top of a pad still gets a high activity, and the pad alone does not.
TEST(Vocals, VoiceInAMix) {
    auto mix = pad();
    const auto sung = voice();
    for (usize i = static_cast<usize>(4.0 * rate); i < mix.size(); ++i) {
        mix[i] += sung[i - static_cast<usize>(4.0 * rate)];
    }
    const auto v = analyse(mix);
    EXPECT_LT(vocal_level(v, 0.5, 3.5), 0.2F);
    EXPECT_GT(vocal_level(v, 4.5, 7.5), 0.4F);
}

/// The stem activity follows the level of the vocal stem.
TEST(Vocals, FromStem) {
    std::vector<f32> stem(static_cast<usize>(2.0 * rate) * 2, 0.0F);
    for (usize f = static_cast<usize>(rate); f < stem.size() / 2; ++f) {
        stem[2 * f] = stem[2 * f + 1] = 0.1F * static_cast<f32>(std::sin(0.05 * static_cast<f64>(f)));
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
    for (usize i = 50; i < 55; ++i) {
        a.values[i] = 1.0F;  // 0.5 s of vocals in 10 s.
    }
    EXPECT_FLOAT_EQ(vocal_level(a, 0.0, 10.0), 0.0F);
    EXPECT_FLOAT_EQ(vocal_level(a, 4.0, 6.0), 1.0F);
    EXPECT_FLOAT_EQ(vocal_level(a, 20.0, 30.0), 0.0F);
    EXPECT_FLOAT_EQ(vocal_level(a, 6.0, 4.0), 0.0F);
}

}  // namespace
