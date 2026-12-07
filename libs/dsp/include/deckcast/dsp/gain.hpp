// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Gain conversion and smooth gain changes. All functions are real-time safe.

#include <cstddef>
#include <span>

namespace dc::dsp {

/// The gain that the functions use for silence: -120 dB.
inline constexpr float silence_db = -120.0F;

/// Converts decibels to a linear gain. Values at or below silence_db give 0.
[[nodiscard]] float db_to_gain(float db) noexcept;

/// Converts a linear gain to decibels. A gain at or below 1e-6 gives silence_db.
[[nodiscard]] float gain_to_db(float gain) noexcept;

/// Multiplies each sample by a constant gain.
void apply_gain(std::span<float> samples, float gain) noexcept;

/// Changes a gain smoothly over a fixed number of frames, to prevent clicks ("zipper noise").
class GainRamp {
public:
    /// Makes a ramp that starts at the given gain and moves over ramp_frames frames.
    explicit GainRamp(float initial_gain = 1.0F, std::size_t ramp_frames = 64) noexcept;

    /// Sets a new target gain. The ramp moves to it over the ramp length.
    void set_target(float gain) noexcept;

    /// Jumps to a gain at once, with no ramp.
    void reset(float gain) noexcept;

    /// Gives the gain that the next frame gets.
    [[nodiscard]] float current() const noexcept { return current_; }

    /// Tells if the ramp has reached its target.
    [[nodiscard]] bool settled() const noexcept { return remaining_ == 0; }

    /// Applies the ramped gain to interleaved audio with the given channel count.
    void process(std::span<float> interleaved, std::size_t channels) noexcept;

private:
    float current_;
    float target_;
    float step_{0.0F};
    std::size_t ramp_frames_;
    std::size_t remaining_{0};
};

}  // namespace dc::dsp
