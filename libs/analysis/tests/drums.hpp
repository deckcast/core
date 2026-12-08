// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Synthetic drum patterns for the tempo tests.

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <vector>

namespace dc::analysis::test {

/// A drum pattern: the tempo, the time of the first beat and the parts that play.
struct DrumPattern {
    double bpm{128.0};            ///< Beats per minute.
    double first_beat_s{0.0};     ///< The time of the first kick.
    double seconds{30.0};         ///< The length of the audio.
    bool offbeat_hats{true};      ///< A hi-hat between the beats.
    bool snare{true};             ///< A snare on beats 2 and 4.
    double sample_rate{44100.0};  ///< The sample rate.
};

/// Gives deterministic noise from -1 to 1.
inline float noise(std::uint32_t& state) {
    state = state * 1664525U + 22695477U;
    return static_cast<float>(state >> 8) / static_cast<float>(1U << 23) - 1.0F;
}

/// Makes interleaved stereo audio of a drum pattern.
inline std::vector<float> drums(const DrumPattern& p) {
    const auto frames = static_cast<std::size_t>(p.seconds * p.sample_rate);
    std::vector<float> mono(frames, 0.0F);
    const double beat = 60.0 / p.bpm;
    std::uint32_t seed = 12345U;
    // Adds a sound that starts at a time: kick (falling sine), snare or hat (noise).
    const auto hit = [&](double at, int kind) {
        if (at < 0.0) {
            return;
        }
        const auto start = static_cast<std::size_t>(std::llround(at * p.sample_rate));
        const double length = kind == 0 ? 0.25 : (kind == 1 ? 0.15 : 0.04);
        const auto count = static_cast<std::size_t>(length * p.sample_rate);
        double phase = 0.0;
        for (std::size_t i = 0; i < count && start + i < frames; ++i) {
            const double t = static_cast<double>(i) / p.sample_rate;
            float v = 0.0F;
            if (kind == 0) {
                phase += 2.0 * std::numbers::pi * (50.0 + 100.0 * std::exp(-t * 30.0)) / p.sample_rate;
                v = static_cast<float>(0.8 * std::exp(-t * 12.0) * std::sin(phase));
            } else if (kind == 1) {
                v = static_cast<float>(0.4 * std::exp(-t * 25.0)) * noise(seed);
            } else {
                v = static_cast<float>(0.2 * std::exp(-t * 90.0)) * noise(seed);
            }
            mono[start + i] += v;
        }
    };
    for (std::int64_t n = 0;; ++n) {
        const double at = p.first_beat_s + static_cast<double>(n) * beat;
        if (at >= p.seconds) {
            break;
        }
        hit(at, 0);
        if (p.snare && n % 2 == 1) {
            hit(at, 1);
        }
        if (p.offbeat_hats) {
            hit(at + beat / 2.0, 2);
        }
    }
    std::vector<float> stereo(frames * 2);
    for (std::size_t i = 0; i < frames; ++i) {
        stereo[2 * i] = stereo[2 * i + 1] = mono[i];
    }
    return stereo;
}

}  // namespace dc::analysis::test
