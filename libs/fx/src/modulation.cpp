// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/fx/effects.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>

#include "util.hpp"

namespace dc::fx {

namespace {

/// The parameters of the flanger.
constexpr std::array<ParamInfo, 4> flanger_params{{
    {"rate", "Rate", 1.0F, 32.0F, 8.0F, ParamUnit::beats, false},
    {"depth", "Depth", 0.0F, 1.0F, 0.7F, ParamUnit::ratio, false},
    {"feedback", "Feedback", -0.95F, 0.95F, 0.5F, ParamUnit::ratio, false},
    {"mix", "Mix", 0.0F, 1.0F, 0.5F, ParamUnit::ratio, false},
}};

/// The parameters of the phaser.
constexpr std::array<ParamInfo, 5> phaser_params{{
    {"rate", "Rate", 1.0F, 32.0F, 4.0F, ParamUnit::beats, false},
    {"depth", "Depth", 0.0F, 1.0F, 0.8F, ParamUnit::ratio, false},
    {"feedback", "Feedback", 0.0F, 0.9F, 0.5F, ParamUnit::ratio, false},
    {"stages", "Stages", 2.0F, 12.0F, 6.0F, ParamUnit::none, true},
    {"mix", "Mix", 0.0F, 1.0F, 0.5F, ParamUnit::ratio, false},
}};

/// The LFO phase offset of the right channel, as a part of a cycle.
constexpr double stereo_offset = 0.25;

/// The shortest flanger delay, in milliseconds.
constexpr double flanger_min_ms = 0.5;

/// The sweep range of the flanger delay at full depth, in milliseconds.
constexpr double flanger_range_ms = 4.5;

/// The lowest phaser frequency, in Hz.
constexpr double phaser_min_hz = 150.0;

/// The ratio from the lowest to the highest phaser frequency at full depth.
constexpr double phaser_span = 40.0;

}  // namespace

/// Makes a flanger with an 8-beat sweep.
Flanger::Flanger() {
    init_params();
}

/// Gives the parameter descriptions.
std::span<const ParamInfo> Flanger::params() const noexcept {
    return flanger_params;
}

/// Allocates delay lines of 20 ms.
Result<void> Flanger::on_prepare(const ProcessSpec& spec) {
    const auto size = static_cast<std::size_t>(std::ceil(0.02 * spec.sample_rate)) + 4;
    for (std::size_t c = 0; c < max_channels; ++c) {
        lines_[c].assign(c < spec.channels ? size : 0, 0.0F);
    }
    depth_.configure(spec.sample_rate, 20.0);
    mix_.configure(spec.sample_rate, 10.0);
    return {};
}

/// Applies a parameter change. The rate is read on each sample.
void Flanger::on_param(std::size_t index, float value) noexcept {
    switch (index) {
        case depth: depth_.set_target(value); break;
        case feedback: feedback_ = value; break;
        case mix: mix_.set_target(value); break;
        default: break;
    }
}

/// Clears the delay lines.
void Flanger::on_reset() noexcept {
    for (auto& line : lines_) {
        std::fill(line.begin(), line.end(), 0.0F);
    }
    write_ = 0;
    depth_.reset(depth_.target());
    mix_.reset(mix_.target());
}

/// Processes one block. The LFO phase comes from the beat position, so the sweep locks to the beat.
void Flanger::on_process(std::span<float> interleaved, std::size_t channels) noexcept {
    const std::size_t frames = interleaved.size() / channels;
    const std::size_t size = lines_[0].size();
    const double frames_per_ms = spec().sample_rate * 0.001;
    const double cycles_per_beat = 1.0 / static_cast<double>(param(rate));
    const double beat0 = clock().beat();
    const double per_frame = clock().beats_per_frame();
    for (std::size_t f = 0; f < frames; ++f) {
        const double d = depth_.next();
        const double m = mix_.next();
        const double phase = (beat0 + static_cast<double>(f) * per_frame) * cycles_per_beat;
        for (std::size_t c = 0; c < channels; ++c) {
            const double lfo = detail::lfo_shape(detail::wrap01(phase + static_cast<double>(c) * stereo_offset));
            const double delay = (flanger_min_ms + d * flanger_range_ms * lfo) * frames_per_ms;
            auto& line = lines_[c];
            double pos = static_cast<double>(write_) - delay;
            if (pos < 0.0) {
                pos += static_cast<double>(size);
            }
            const auto i0 = static_cast<std::size_t>(pos);
            const double frac = pos - static_cast<double>(i0);
            const std::size_t i1 = i0 + 1 < size ? i0 + 1 : 0;
            const double y = line[i0] + frac * (line[i1] - line[i0]);
            float& s = interleaved[f * channels + c];
            const double x = s;
            line[write_] = static_cast<float>(x + detail::soft_limit(feedback_ * y));
            s = static_cast<float>(x * (1.0 - m) + y * m);
        }
        write_ = write_ + 1 < size ? write_ + 1 : 0;
    }
}

/// Makes a six-stage phaser with a 4-beat sweep.
Phaser::Phaser() {
    init_params();
}

/// Gives the parameter descriptions.
std::span<const ParamInfo> Phaser::params() const noexcept {
    return phaser_params;
}

/// Sets the smoothing for the sample rate.
Result<void> Phaser::on_prepare(const ProcessSpec& spec) {
    depth_.configure(spec.sample_rate, 20.0);
    mix_.configure(spec.sample_rate, 10.0);
    return {};
}

/// Applies a parameter change. The rate is read on each sample.
void Phaser::on_param(std::size_t index, float value) noexcept {
    switch (index) {
        case depth: depth_.set_target(value); break;
        case feedback: feedback_ = value; break;
        case stages: stages_ = std::clamp<std::size_t>(static_cast<std::size_t>(value), 2, max_stages); break;
        case mix: mix_.set_target(value); break;
        default: break;
    }
}

/// Clears the filters.
void Phaser::on_reset() noexcept {
    state_ = {};
    last_ = {};
    depth_.reset(depth_.target());
    mix_.reset(mix_.target());
}

/// Processes one block. Each channel has one all-pass coefficient for each sample, from an LFO
/// that locks to the beat.
void Phaser::on_process(std::span<float> interleaved, std::size_t channels) noexcept {
    const std::size_t frames = interleaved.size() / channels;
    const double sr = spec().sample_rate;
    const double cycles_per_beat = 1.0 / static_cast<double>(param(rate));
    const double beat0 = clock().beat();
    const double per_frame = clock().beats_per_frame();
    for (std::size_t f = 0; f < frames; ++f) {
        const double d = depth_.next();
        const double m = mix_.next();
        const double phase = (beat0 + static_cast<double>(f) * per_frame) * cycles_per_beat;
        for (std::size_t c = 0; c < channels; ++c) {
            const double lfo = detail::lfo_shape(detail::wrap01(phase + static_cast<double>(c) * stereo_offset));
            const double fc = std::min(phaser_min_hz * std::pow(phaser_span, d * lfo), 0.45 * sr);
            const double t = std::tan(std::numbers::pi * fc / sr);
            const double a = (t - 1.0) / (t + 1.0);
            float& s = interleaved[f * channels + c];
            const double x = s;
            double v = x + detail::soft_limit(feedback_ * last_[c]);
            for (std::size_t k = 0; k < stages_; ++k) {
                double& z = state_[c][k];
                const double y = a * v + z;
                z = v - a * y;
                v = y;
            }
            last_[c] = v;
            s = static_cast<float>(x * (1.0 - m) + v * m);
        }
    }
}

}  // namespace dc::fx
