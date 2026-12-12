// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Synthetic drum patterns for the tempo tests.

#include <deckcast/base/types.hpp>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <vector>

namespace dc::analysis::test {

/// A drum pattern: the tempo, the time of the first beat and the parts that play.
struct DrumPattern {
    f64 bpm{128.0};            ///< Beats per minute.
    f64 first_beat_s{0.0};     ///< The time of the first kick.
    f64 seconds{30.0};         ///< The length of the audio.
    bool offbeat_hats{true};   ///< A hi-hat between the beats.
    bool snare{true};          ///< A snare on beats 2 and 4.
    f64 sample_rate{44100.0};  ///< The sample rate.
};

/// Gives deterministic noise from -1 to 1.
inline f32 noise(u32& state) {
    state = state * 1664525U + 22695477U;
    return static_cast<f32>(state >> 8) / static_cast<f32>(1U << 23) - 1.0F;
}

/// Makes interleaved stereo audio of a drum pattern.
inline std::vector<f32> drums(const DrumPattern& p) {
    const auto frames = static_cast<usize>(p.seconds * p.sample_rate);
    std::vector<f32> mono(frames, 0.0F);
    const f64 beat = 60.0 / p.bpm;
    u32 seed = 12345U;
    // Adds a sound that starts at a time: kick (falling sine), snare or hat (noise).
    const auto hit = [&](f64 at, int kind) {
        if (at < 0.0) {
            return;
        }
        const auto start = static_cast<usize>(std::llround(at * p.sample_rate));
        const f64 length = kind == 0 ? 0.25 : (kind == 1 ? 0.15 : 0.04);
        const auto count = static_cast<usize>(length * p.sample_rate);
        f64 phase = 0.0;
        for (usize i = 0; i < count && start + i < frames; ++i) {
            const f64 t = static_cast<f64>(i) / p.sample_rate;
            f32 v = 0.0F;
            if (kind == 0) {
                phase += 2.0 * std::numbers::pi * (50.0 + 100.0 * std::exp(-t * 30.0)) / p.sample_rate;
                v = static_cast<f32>(0.8 * std::exp(-t * 12.0) * std::sin(phase));
            } else if (kind == 1) {
                v = static_cast<f32>(0.4 * std::exp(-t * 25.0)) * noise(seed);
            } else {
                v = static_cast<f32>(0.2 * std::exp(-t * 90.0)) * noise(seed);
            }
            mono[start + i] += v;
        }
    };
    for (s64 n = 0;; ++n) {
        const f64 at = p.first_beat_s + static_cast<f64>(n) * beat;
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
    std::vector<f32> stereo(frames * 2);
    for (usize i = 0; i < frames; ++i) {
        stereo[2 * i] = stereo[2 * i + 1] = mono[i];
    }
    return stereo;
}

}  // namespace dc::analysis::test
