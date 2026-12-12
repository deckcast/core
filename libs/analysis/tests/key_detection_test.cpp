// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/analysis/key_detection.hpp>

#include <deckcast/base/types.hpp>

#include <gtest/gtest.h>

#include <cmath>
#include <numbers>
#include <span>
#include <vector>

using dc::f32;
using dc::f64;
using dc::usize;

namespace {

using dc::analysis::Key;
using dc::analysis::key_name;
using dc::analysis::KeyAnalyzer;
using dc::analysis::Mode;

/// Gives the frequency of a MIDI note, with A4 at a tuning frequency.
f64 frequency(int note, f64 tuning_hz = 440.0) {
    return tuning_hz * std::pow(2.0, (note - 69) / 12.0);
}

/// Makes stereo audio of chords: each chord is a list of MIDI notes and plays for one second.
/// Each note has six harmonics, so the chromagram also gets overtones, as with real instruments.
std::vector<f32> chords(const std::vector<std::vector<int>>& progression, int repeats, f64 rate,
                        f64 tuning_hz = 440.0) {
    const auto chord_frames = static_cast<usize>(rate);
    std::vector<f32> audio;
    audio.reserve(progression.size() * static_cast<usize>(repeats) * chord_frames * 2);
    for (int r = 0; r < repeats; ++r) {
        for (const auto& chord : progression) {
            for (usize i = 0; i < chord_frames; ++i) {
                const f64 t = static_cast<f64>(i) / rate;
                f64 v = 0.0;
                for (const int note : chord) {
                    for (int h = 1; h <= 6; ++h) {
                        v += std::sin(2.0 * std::numbers::pi * frequency(note, tuning_hz) * h * t) / h;
                    }
                }
                const auto s = static_cast<f32>(0.05 * v * std::exp(-t * 2.0));
                audio.push_back(s);
                audio.push_back(s);
            }
        }
    }
    return audio;
}

/// Gives a triad with a bass note: the root an octave and a half lower.
std::vector<int> triad(int root, bool minor) {
    return {root - 12, root, root + (minor ? 3 : 4), root + 7};
}

/// Detects the key of audio.
std::optional<dc::analysis::KeyEstimate> detect(const std::vector<f32>& audio, f64 rate,
                                                const dc::analysis::KeyOptions& options = {}) {
    KeyAnalyzer analyzer(rate, 2, options);
    const std::span<const f32> all(audio);
    for (usize at = 0; at < all.size(); at += 8192) {
        analyzer.add(all.subspan(at, std::min<usize>(8192, all.size() - at)));
    }
    return analyzer.finish();
}

/// I-IV-V-I in each major key gives that key.
TEST(KeyDetection, MajorKeys) {
    for (int tonic = 0; tonic < 12; ++tonic) {
        const int root = 48 + tonic + (tonic < 7 ? 12 : 0);  // From G3 to F#4.
        const auto audio = chords(
            {triad(root, false), triad(root + 5, false), triad(root + 7, false), triad(root, false)}, 1, 44100.0);
        const auto k = detect(audio, 44100.0);
        ASSERT_TRUE(k.has_value());
        EXPECT_EQ(k->key, (Key{tonic, Mode::major}))
            << "expected " << key_name({tonic, Mode::major}) << ", got " << key_name(k->key);
    }
}

/// i-iv-V-i (harmonic minor) in each minor key gives that key.
TEST(KeyDetection, MinorKeys) {
    for (int tonic = 0; tonic < 12; ++tonic) {
        const int root = 48 + tonic + (tonic < 7 ? 12 : 0);  // From G3 to F#4.
        const auto audio =
            chords({triad(root, true), triad(root + 5, true), triad(root + 7, false), triad(root, true)}, 1, 48000.0);
        const auto k = detect(audio, 48000.0);
        ASSERT_TRUE(k.has_value());
        EXPECT_EQ(k->key, (Key{tonic, Mode::minor}))
            << "expected " << key_name({tonic, Mode::minor}) << ", got " << key_name(k->key);
        EXPECT_GT(k->confidence, 0.0);
    }
}

/// Music tuned a quarter tone flat is between two semitones of 440 Hz tuning: the tuning option corrects it.
TEST(KeyDetection, TuningOption) {
    const f64 tuning = 440.0 * std::pow(2.0, -0.5 / 12.0);  // A quarter tone flat.
    const auto audio =
        chords({triad(60, false), triad(65, false), triad(67, false), triad(60, false)}, 1, 44100.0, tuning);
    dc::analysis::KeyOptions options;
    options.tuning_hz = tuning;
    const auto k = detect(audio, 44100.0, options);
    ASSERT_TRUE(k.has_value());
    EXPECT_EQ(k->key, (Key{0, Mode::major}));
}

/// Silence gives no key; finish() starts again.
TEST(KeyDetection, SilenceAndRestart) {
    KeyAnalyzer analyzer(44100.0, 2);
    const std::vector<f32> zeros(44100 * 2 * 2, 0.0F);
    analyzer.add(zeros);
    EXPECT_FALSE(analyzer.finish().has_value());

    analyzer.add(chords({triad(62, false), triad(67, false), triad(69, false)}, 2, 44100.0));
    const auto d = analyzer.finish();
    ASSERT_TRUE(d.has_value());
    EXPECT_EQ(d->key, (Key{2, Mode::major}));
    EXPECT_FALSE(analyzer.finish().has_value());
}

/// key_of_chroma() scores all 24 keys; a flat chromagram has no key.
TEST(KeyDetection, KeyOfChroma) {
    // The C major scale, with the tonic triad stronger.
    const std::array<f64, 12> c_major{1.0, 0.0, 0.5, 0.0, 0.8, 0.5, 0.0, 0.9, 0.0, 0.5, 0.0, 0.4};
    const auto k = dc::analysis::key_of_chroma(c_major);
    ASSERT_TRUE(k.has_value());
    EXPECT_EQ(k->key, (Key{0, Mode::major}));
    EXPECT_GT(k->scores[0], k->scores[12 + 9]);  // C major more than A minor.
    std::array<f64, 12> flat{};
    flat.fill(0.5);
    EXPECT_FALSE(dc::analysis::key_of_chroma(flat).has_value());
}

}  // namespace
