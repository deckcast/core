// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/fx/effects.hpp>

#include <deckcast/base/types.hpp>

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
constexpr f64 stereo_offset = 0.25;

/// The shortest flanger delay, in milliseconds.
constexpr f64 flanger_min_ms = 0.5;

/// The sweep range of the flanger delay at full depth, in milliseconds.
constexpr f64 flanger_range_ms = 4.5;

/// The lowest phaser frequency, in Hz.
constexpr f64 phaser_min_hz = 150.0;

/// The ratio from the lowest to the highest phaser frequency at full depth.
constexpr f64 phaser_span = 40.0;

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
    const auto size = static_cast<usize>(std::ceil(0.02 * spec.sample_rate)) + 4;
    for (usize c = 0; c < max_channels; ++c) {
        lines_[c].assign(c < spec.channels ? size : 0, 0.0F);
    }
    depth_.configure(spec.sample_rate, 20.0);
    mix_.configure(spec.sample_rate, 10.0);
    return {};
}

/// Applies a parameter change. The rate is read on each sample.
void Flanger::on_param(usize index, f32 value) noexcept {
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
void Flanger::on_process(std::span<f32> interleaved, usize channels) noexcept {
    const usize frames = interleaved.size() / channels;
    const usize size = lines_[0].size();
    const f64 frames_per_ms = spec().sample_rate * 0.001;
    const f64 cycles_per_beat = 1.0 / static_cast<f64>(param(rate));
    const f64 beat0 = clock().beat();
    const f64 per_frame = clock().beats_per_frame();
    for (usize f = 0; f < frames; ++f) {
        const f64 d = depth_.next();
        const f64 m = mix_.next();
        const f64 phase = (beat0 + static_cast<f64>(f) * per_frame) * cycles_per_beat;
        for (usize c = 0; c < channels; ++c) {
            const f64 lfo = detail::lfo_shape(detail::wrap01(phase + static_cast<f64>(c) * stereo_offset));
            const f64 delay = (flanger_min_ms + d * flanger_range_ms * lfo) * frames_per_ms;
            auto& line = lines_[c];
            f64 pos = static_cast<f64>(write_) - delay;
            if (pos < 0.0) {
                pos += static_cast<f64>(size);
            }
            const auto i0 = static_cast<usize>(pos);
            const f64 frac = pos - static_cast<f64>(i0);
            const usize i1 = i0 + 1 < size ? i0 + 1 : 0;
            const f64 y = line[i0] + frac * (line[i1] - line[i0]);
            f32& s = interleaved[f * channels + c];
            const f64 x = s;
            line[write_] = static_cast<f32>(x + detail::soft_limit(feedback_ * y));
            s = static_cast<f32>(x * (1.0 - m) + y * m);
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
void Phaser::on_param(usize index, f32 value) noexcept {
    switch (index) {
        case depth: depth_.set_target(value); break;
        case feedback: feedback_ = value; break;
        case stages: stages_ = std::clamp<usize>(static_cast<usize>(value), 2, max_stages); break;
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
void Phaser::on_process(std::span<f32> interleaved, usize channels) noexcept {
    const usize frames = interleaved.size() / channels;
    const f64 sr = spec().sample_rate;
    const f64 cycles_per_beat = 1.0 / static_cast<f64>(param(rate));
    const f64 beat0 = clock().beat();
    const f64 per_frame = clock().beats_per_frame();
    for (usize f = 0; f < frames; ++f) {
        const f64 d = depth_.next();
        const f64 m = mix_.next();
        const f64 phase = (beat0 + static_cast<f64>(f) * per_frame) * cycles_per_beat;
        for (usize c = 0; c < channels; ++c) {
            const f64 lfo = detail::lfo_shape(detail::wrap01(phase + static_cast<f64>(c) * stereo_offset));
            const f64 fc = std::min(phaser_min_hz * std::pow(phaser_span, d * lfo), 0.45 * sr);
            const f64 t = std::tan(std::numbers::pi * fc / sr);
            const f64 a = (t - 1.0) / (t + 1.0);
            f32& s = interleaved[f * channels + c];
            const f64 x = s;
            f64 v = x + detail::soft_limit(feedback_ * last_[c]);
            for (usize k = 0; k < stages_; ++k) {
                f64& z = state_[c][k];
                const f64 y = a * v + z;
                z = v - a * y;
                v = y;
            }
            last_[c] = v;
            s = static_cast<f32>(x * (1.0 - m) + v * m);
        }
    }
}

}  // namespace dc::fx
