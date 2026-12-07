// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/dsp/gain.hpp>

#include <algorithm>
#include <cmath>

namespace dc::dsp {

/// Converts decibels to a linear gain. Values at or below silence_db give 0.
float db_to_gain(float db) noexcept {
    return db <= silence_db ? 0.0F : std::pow(10.0F, db / 20.0F);
}

/// Converts a linear gain to decibels. A gain at or below 1e-6 gives silence_db.
float gain_to_db(float gain) noexcept {
    return gain <= 1e-6F ? silence_db : 20.0F * std::log10(gain);
}

/// Multiplies each sample by a constant gain.
void apply_gain(std::span<float> samples, float gain) noexcept {
    for (float& s : samples) {
        s *= gain;
    }
}

/// Makes a ramp that starts at the given gain and moves over ramp_frames frames.
GainRamp::GainRamp(float initial_gain, std::size_t ramp_frames) noexcept
    : current_(initial_gain), target_(initial_gain), ramp_frames_(std::max<std::size_t>(ramp_frames, 1)) {}

/// Sets a new target gain. The ramp moves to it over the ramp length.
void GainRamp::set_target(float gain) noexcept {
    target_ = gain;
    remaining_ = ramp_frames_;
    step_ = (target_ - current_) / static_cast<float>(ramp_frames_);
}

/// Jumps to a gain at once, with no ramp.
void GainRamp::reset(float gain) noexcept {
    current_ = gain;
    target_ = gain;
    remaining_ = 0;
    step_ = 0.0F;
}

/// Applies the ramped gain to interleaved audio with the given channel count.
void GainRamp::process(std::span<float> interleaved, std::size_t channels) noexcept {
    if (channels == 0) {
        return;
    }
    const std::size_t frames = interleaved.size() / channels;
    std::size_t i = 0;
    for (std::size_t f = 0; f < frames; ++f) {
        if (remaining_ > 0) {
            current_ += step_;
            if (--remaining_ == 0) {
                current_ = target_;
            }
        }
        for (std::size_t c = 0; c < channels; ++c) {
            interleaved[i++] *= current_;
        }
    }
}

}  // namespace dc::dsp
