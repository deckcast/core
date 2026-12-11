// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/fx/effects.hpp>

#include <algorithm>
#include <cmath>

#include "util.hpp"

namespace dc::fx {

namespace {

/// The parameters of the echo.
constexpr std::array<ParamInfo, 6> echo_params{{
    {"beats", "Time", 0.0625F, 4.0F, 0.75F, ParamUnit::beats, false},
    {"feedback", "Feedback", 0.0F, 0.95F, 0.5F, ParamUnit::ratio, false},
    {"wet", "Wet", 0.0F, 1.0F, 0.5F, ParamUnit::ratio, false},
    {"tone", "Tone", -1.0F, 1.0F, 0.0F, ParamUnit::ratio, false},
    {"ping_pong", "Ping-pong", 0.0F, 1.0F, 0.0F, ParamUnit::toggle, true},
    {"send", "Send", 0.0F, 1.0F, 1.0F, ParamUnit::ratio, false},
}};

}  // namespace

/// Makes an echo of 3/4 beat.
Echo::Echo() {
    init_params();
}

/// Gives the parameter descriptions.
std::span<const ParamInfo> Echo::params() const noexcept {
    return echo_params;
}

/// Allocates the delay lines for the longest delay.
Result<void> Echo::on_prepare(const ProcessSpec& spec) {
    const auto size = static_cast<std::size_t>(std::ceil(max_delay_seconds * spec.sample_rate)) + 4;
    for (std::size_t c = 0; c < max_channels; ++c) {
        lines_[c].assign(c < spec.channels ? size : 0, 0.0F);
    }
    delay_.configure(spec.sample_rate, 60.0);
    wet_.configure(spec.sample_rate, 10.0);
    send_.configure(spec.sample_rate, 10.0);
    return {};
}

/// Applies a parameter change.
void Echo::on_param(std::size_t index, float value) noexcept {
    switch (index) {
        case beats: update_delay(); break;
        case feedback: feedback_ = value; break;
        case wet: wet_.set_target(value); break;
        case tone: update_tone(); break;
        case ping_pong: ping_pong_ = value >= 0.5F; break;
        case send: send_.set_target(value); break;
        default: break;
    }
}

/// Recalculates the delay time after a tempo change.
void Echo::on_tempo() noexcept {
    update_delay();
}

/// Sets the target delay from the beats and the tempo. The delay moves smoothly to the new time,
/// as a tape echo does.
void Echo::update_delay() noexcept {
    const double limit = static_cast<double>(lines_[0].size()) - 3.0;
    delay_.set_target(std::clamp(clock().frames_for(param(beats)), 1.0, std::max(limit, 1.0)));
}

/// Calculates the loop filter: a one-pole low-pass for negative tone, a one-pole high-pass for
/// positive tone.
void Echo::update_tone() noexcept {
    const double t = param(tone);
    const double sr = spec().sample_rate;
    lp_coeff_ = t < 0.0 ? detail::one_pole(sr, 20000.0 * std::pow(500.0 / 20000.0, -t)) : 1.0;
    hp_coeff_ = t > 0.0 ? detail::one_pole(sr, 20.0 * std::pow(100.0, t)) : 0.0;
}

/// Clears the delay lines and the loop filters.
void Echo::on_reset() noexcept {
    for (auto& line : lines_) {
        std::fill(line.begin(), line.end(), 0.0F);
    }
    write_ = 0;
    lp_state_ = {};
    hp_state_ = {};
    delay_.reset(delay_.target());
    wet_.reset(wet_.target());
    send_.reset(send_.target());
}

/// Reads a delay line at a fractional delay, with linear interpolation.
double Echo::read(std::size_t channel, double delay) const noexcept {
    const auto& line = lines_[channel];
    const auto size = static_cast<double>(line.size());
    double pos = static_cast<double>(write_) - delay;
    if (pos < 0.0) {
        pos += size;
    }
    const auto i0 = static_cast<std::size_t>(pos);
    const double frac = pos - static_cast<double>(i0);
    const std::size_t i1 = i0 + 1 < line.size() ? i0 + 1 : 0;
    return line[i0] + frac * (line[i1] - line[i0]);
}

/// Processes one block: reads the echoes, filters and limits the feedback, and writes the input
/// plus the feedback into the delay lines.
void Echo::on_process(std::span<float> interleaved, std::size_t channels) noexcept {
    const std::size_t frames = interleaved.size() / channels;
    const std::size_t size = lines_[0].size();
    const bool pong = ping_pong_ && channels == 2;
    for (std::size_t f = 0; f < frames; ++f) {
        const double d = delay_.next();
        const double w = wet_.next();
        const double s = send_.next();
        std::array<double, max_channels> echo{};
        std::array<double, max_channels> loop{};
        for (std::size_t c = 0; c < channels; ++c) {
            echo[c] = read(c, d);
            lp_state_[c] += lp_coeff_ * (echo[c] - lp_state_[c]);
            hp_state_[c] += hp_coeff_ * (lp_state_[c] - hp_state_[c]);
            loop[c] = detail::soft_limit(feedback_ * (lp_state_[c] - hp_state_[c]));
        }
        float* frame = &interleaved[f * channels];
        if (pong) {
            const double mono = 0.5 * (static_cast<double>(frame[0]) + frame[1]) * s;
            lines_[0][write_] = static_cast<float>(mono + loop[1]);
            lines_[1][write_] = static_cast<float>(loop[0]);
        } else {
            for (std::size_t c = 0; c < channels; ++c) {
                lines_[c][write_] = static_cast<float>(frame[c] * s + loop[c]);
            }
        }
        for (std::size_t c = 0; c < channels; ++c) {
            frame[c] = static_cast<float>(frame[c] + w * echo[c]);
        }
        write_ = write_ + 1 < size ? write_ + 1 : 0;
    }
}

}  // namespace dc::fx
