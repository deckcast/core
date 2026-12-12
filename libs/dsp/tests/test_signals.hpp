// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Test signals for the dc_dsp tests.

#include <deckcast/base/types.hpp>

#include <cmath>
#include <cstddef>
#include <numbers>
#include <vector>

namespace dc::dsp::test {

/// Makes interleaved sine audio with the same signal in each channel.
inline std::vector<f32> sine(f64 sample_rate, f64 freq_hz, usize frames, usize channels = 1, f32 amplitude = 1.0F) {
    std::vector<f32> out(frames * channels);
    for (usize f = 0; f < frames; ++f) {
        const auto v = static_cast<f32>(amplitude *
                                        std::sin(2.0 * std::numbers::pi * freq_hz * static_cast<f64>(f) / sample_rate));
        for (usize c = 0; c < channels; ++c) {
            out[f * channels + c] = v;
        }
    }
    return out;
}

/// Gives the RMS level of one channel of interleaved audio, from frame "from", in decibels.
inline f64 channel_rms_db(const std::vector<f32>& interleaved, usize channels, usize channel, usize from) {
    f64 sum = 0.0;
    usize n = 0;
    for (usize i = from * channels + channel; i < interleaved.size(); i += channels) {
        sum += static_cast<f64>(interleaved[i]) * interleaved[i];
        ++n;
    }
    return n == 0 ? -300.0 : 10.0 * std::log10(sum / static_cast<f64>(n) + 1e-30);
}

}  // namespace dc::dsp::test
