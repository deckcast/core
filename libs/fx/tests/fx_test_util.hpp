// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Signals and helpers for the dc_fx tests.

#include <deckcast/fx/effect.hpp>

#include <deckcast/base/types.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <numbers>
#include <span>
#include <vector>

namespace dc::fx::test {

/// The sample rate of the tests.
inline constexpr f64 rate = 48000.0;

/// Makes interleaved sine audio with the same signal in each channel.
inline std::vector<f32> sine(f64 freq_hz, usize frames, usize channels = 1, f32 amplitude = 0.5F) {
    std::vector<f32> out(frames * channels);
    for (usize f = 0; f < frames; ++f) {
        const auto v =
            static_cast<f32>(amplitude * std::sin(2.0 * std::numbers::pi * freq_hz * static_cast<f64>(f) / rate));
        for (usize c = 0; c < channels; ++c) {
            out[f * channels + c] = v;
        }
    }
    return out;
}

/// Gives the RMS level of one channel from frame "from", in decibels.
inline f64 rms_db(const std::vector<f32>& interleaved, usize channels, usize channel, usize from,
                  usize to = static_cast<usize>(-1)) {
    f64 sum = 0.0;
    usize n = 0;
    const usize end = std::min(to * channels, interleaved.size());
    for (usize i = from * channels + channel; i < end; i += channels) {
        sum += static_cast<f64>(interleaved[i]) * interleaved[i];
        ++n;
    }
    return n == 0 ? -300.0 : 10.0 * std::log10(sum / static_cast<f64>(n) + 1e-30);
}

/// Processes audio through an effect in blocks of a fixed size.
inline void run(Effect& effect, std::vector<f32>& audio, usize channels, usize block = 512) {
    const usize step = block * channels;
    for (usize start = 0; start < audio.size(); start += step) {
        const usize n = std::min(step, audio.size() - start);
        effect.process(std::span<f32>(audio).subspan(start, n), channels);
    }
}

/// Prepares an effect at the test rate, with blocks of 512 frames.
inline void prepare(Effect& effect, usize channels) {
    static_cast<void>(effect.prepare(ProcessSpec{rate, 512, channels}));
}

/// Gives the largest change between two adjacent samples of one channel.
inline f32 max_step(const std::vector<f32>& interleaved, usize channels, usize channel) {
    f32 largest = 0.0F;
    for (usize i = channel + channels; i < interleaved.size(); i += channels) {
        largest = std::max(largest, std::abs(interleaved[i] - interleaved[i - channels]));
    }
    return largest;
}

}  // namespace dc::fx::test
