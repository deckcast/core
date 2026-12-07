// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Test signals for the dc_dsp tests.

#include <cmath>
#include <cstddef>
#include <numbers>
#include <vector>

namespace dc::dsp::test {

/// Makes interleaved sine audio with the same signal in each channel.
inline std::vector<float> sine(double sample_rate, double freq_hz, std::size_t frames, std::size_t channels = 1,
                               float amplitude = 1.0F) {
    std::vector<float> out(frames * channels);
    for (std::size_t f = 0; f < frames; ++f) {
        const auto v = static_cast<float>(
            amplitude * std::sin(2.0 * std::numbers::pi * freq_hz * static_cast<double>(f) / sample_rate));
        for (std::size_t c = 0; c < channels; ++c) {
            out[f * channels + c] = v;
        }
    }
    return out;
}

/// Gives the RMS level of one channel of interleaved audio, from frame "from", in decibels.
inline double channel_rms_db(const std::vector<float>& interleaved, std::size_t channels, std::size_t channel,
                             std::size_t from) {
    double sum = 0.0;
    std::size_t n = 0;
    for (std::size_t i = from * channels + channel; i < interleaved.size(); i += channels) {
        sum += static_cast<double>(interleaved[i]) * interleaved[i];
        ++n;
    }
    return n == 0 ? -300.0 : 10.0 * std::log10(sum / static_cast<double>(n) + 1e-30);
}

}  // namespace dc::dsp::test
