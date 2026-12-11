// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/fx/effects.hpp>

#include <algorithm>
#include <cmath>

namespace dc::fx {

namespace {

/// The parameters of the beat roll.
constexpr std::array<ParamInfo, 2> roll_params{{
    {"beats", "Length", 0.03125F, 4.0F, 0.25F, ParamUnit::beats, false},
    {"active", "Active", 0.0F, 1.0F, 0.0F, ParamUnit::toggle, true},
}};

/// The crossfade time at the loop point, in milliseconds.
constexpr double loop_fade_ms = 2.0;

/// The ramp time when the roll starts or stops, in milliseconds.
constexpr double switch_ms = 3.0;

}  // namespace

/// Makes an inactive roll of 1/4 beat.
BeatRoll::BeatRoll() {
    init_params();
}

/// Gives the parameter descriptions.
std::span<const ParamInfo> BeatRoll::params() const noexcept {
    return roll_params;
}

/// Allocates the recording buffer for the longest slice.
Result<void> BeatRoll::on_prepare(const ProcessSpec& spec) {
    capacity_ = static_cast<std::size_t>(std::ceil(max_seconds * spec.sample_rate));
    fade_ = std::max<std::size_t>(1, static_cast<std::size_t>(std::lround(loop_fade_ms * 0.001 * spec.sample_rate)));
    for (std::size_t c = 0; c < max_channels; ++c) {
        buffer_[c].assign(c < spec.channels ? capacity_ : 0, 0.0F);
    }
    gain_.configure(spec.sample_rate, switch_ms);
    return {};
}

/// Applies a parameter change. A change of length while the roll is active takes effect at the
/// loop point.
void BeatRoll::on_param(std::size_t index, float value) noexcept {
    if (index == beats) {
        update_length();
    } else if (index == active) {
        const bool on = value >= 0.5F;
        if (on && !active_) {
            active_ = true;
            start();
        } else if (!on && active_) {
            active_ = false;
            gain_.set_target(0.0);
        }
    }
}

/// Recalculates the slice length after a tempo change.
void BeatRoll::on_tempo() noexcept {
    update_length();
}

/// Calculates the wanted slice length from the beats and the tempo.
void BeatRoll::update_length() noexcept {
    const double wanted = std::round(clock().frames_for(param(beats)));
    const auto low = static_cast<double>(2 * fade_);
    const auto high = static_cast<double>(capacity_ > fade_ ? capacity_ - fade_ : 0);
    pending_ = static_cast<std::size_t>(std::clamp(wanted, low, std::max(low, high)));
    if (!rolling_) {
        length_ = pending_;
    }
}

/// Starts to record and roll from the next frame.
void BeatRoll::start() noexcept {
    write_ = 0;
    read_ = 0;
    length_ = pending_;
    rolling_ = true;
    gain_.reset(1.0);
}

/// Stops the roll, or starts the recording again when the roll is active.
void BeatRoll::on_reset() noexcept {
    if (active_) {
        start();
    } else {
        rolling_ = false;
        gain_.reset(0.0);
        length_ = pending_;
    }
}

/// Processes one block. The input is recorded while there is space. The first pass plays the
/// live audio; then the playback position returns to the start of the slice. Over the last fade_
/// frames of each pass, the output crossfades from the audio after the slice to the audio at its
/// start, so the loop point does not click.
void BeatRoll::on_process(std::span<float> interleaved, std::size_t channels) noexcept {
    if (!rolling_) {
        return;
    }
    const std::size_t frames = interleaved.size() / channels;
    for (std::size_t f = 0; f < frames; ++f) {
        float* frame = &interleaved[f * channels];
        if (write_ < capacity_) {
            for (std::size_t c = 0; c < channels; ++c) {
                buffer_[c][write_] = frame[c];
            }
            ++write_;
        }
        if (read_ == length_ && pending_ > length_) {
            length_ = pending_;  // A longer slice continues with the recorded audio.
        }
        const auto g = static_cast<float>(gain_.next());
        for (std::size_t c = 0; c < channels; ++c) {
            const auto& buf = buffer_[c];
            float roll = buf[read_];
            if (read_ >= length_) {
                const float t = static_cast<float>(read_ - length_) / static_cast<float>(fade_);
                roll = roll * (1.0F - t) + buf[read_ - length_] * t;
            }
            frame[c] = roll * g + frame[c] * (1.0F - g);
        }
        if (++read_ >= length_ + fade_) {
            read_ = fade_;
            length_ = std::min(length_, pending_);  // A shorter slice starts at the loop point.
        }
    }
    if (!active_ && gain_.settled() && gain_.value() == 0.0) {
        rolling_ = false;
        length_ = pending_;
    }
}

}  // namespace dc::fx
