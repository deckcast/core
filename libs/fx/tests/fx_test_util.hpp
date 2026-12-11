// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Signals and helpers for the dc_fx tests.

#include <deckcast/fx/effect.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <numbers>
#include <span>
#include <vector>

namespace dc::fx::test {

/// The sample rate of the tests.
inline constexpr double rate = 48000.0;

/// Makes interleaved sine audio with the same signal in each channel.
inline std::vector<float> sine(double freq_hz, std::size_t frames, std::size_t channels = 1, float amplitude = 0.5F) {
    std::vector<float> out(frames * channels);
    for (std::size_t f = 0; f < frames; ++f) {
        const auto v =
            static_cast<float>(amplitude * std::sin(2.0 * std::numbers::pi * freq_hz * static_cast<double>(f) / rate));
        for (std::size_t c = 0; c < channels; ++c) {
            out[f * channels + c] = v;
        }
    }
    return out;
}

/// Gives the RMS level of one channel from frame "from", in decibels.
inline double rms_db(const std::vector<float>& interleaved, std::size_t channels, std::size_t channel, std::size_t from,
                     std::size_t to = static_cast<std::size_t>(-1)) {
    double sum = 0.0;
    std::size_t n = 0;
    const std::size_t end = std::min(to * channels, interleaved.size());
    for (std::size_t i = from * channels + channel; i < end; i += channels) {
        sum += static_cast<double>(interleaved[i]) * interleaved[i];
        ++n;
    }
    return n == 0 ? -300.0 : 10.0 * std::log10(sum / static_cast<double>(n) + 1e-30);
}

/// Processes audio through an effect in blocks of a fixed size.
inline void run(Effect& effect, std::vector<float>& audio, std::size_t channels, std::size_t block = 512) {
    const std::size_t step = block * channels;
    for (std::size_t start = 0; start < audio.size(); start += step) {
        const std::size_t n = std::min(step, audio.size() - start);
        effect.process(std::span<float>(audio).subspan(start, n), channels);
    }
}

/// Prepares an effect at the test rate, with blocks of 512 frames.
inline void prepare(Effect& effect, std::size_t channels) {
    static_cast<void>(effect.prepare(ProcessSpec{rate, 512, channels}));
}

/// Gives the largest change between two adjacent samples of one channel.
inline float max_step(const std::vector<float>& interleaved, std::size_t channels, std::size_t channel) {
    float largest = 0.0F;
    for (std::size_t i = channel + channels; i < interleaved.size(); i += channels) {
        largest = std::max(largest, std::abs(interleaved[i] - interleaved[i - channels]));
    }
    return largest;
}

}  // namespace dc::fx::test
