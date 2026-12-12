// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/fx/effects.hpp>

#include <deckcast/base/types.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace dc::fx {

namespace detail {

/// Sets the time constant in milliseconds at a sample rate.
void Smoother::configure(f64 sample_rate, f64 time_ms) noexcept {
    const f64 samples = time_ms * 0.001 * sample_rate;
    coeff_ = samples <= 1.0 ? 1.0 : 1.0 - std::exp(-1.0 / samples);
}

/// Moves one step and gives the new value.
f64 Smoother::next() noexcept {
    if (value_ != target_) {
        value_ += coeff_ * (target_ - value_);
        if (std::abs(target_ - value_) < 1e-5) {
            value_ = target_;
        }
    }
    return value_;
}

/// Sets the cutoff and the damping, with the trapezoidal integrator gain g = tan(pi * fc / fs).
void StateVariableFilter::set(f64 sample_rate, f64 cutoff_hz, f64 k) noexcept {
    const f64 fc = std::clamp(cutoff_hz, 10.0, 0.45 * sample_rate);
    const f64 g = std::tan(std::numbers::pi * fc / sample_rate);
    k_ = k;
    a1_ = 1.0 / (1.0 + g * (g + k));
    a2_ = g * a1_;
    a3_ = g * a2_;
}

/// Filters one sample of a channel and gives the low-pass and high-pass outputs.
f64 StateVariableFilter::tick(usize channel, f64 in, f64& high) noexcept {
    f64& ic1 = ic1_[channel];
    f64& ic2 = ic2_[channel];
    const f64 v3 = in - ic2;
    const f64 v1 = a1_ * ic1 + a2_ * v3;
    const f64 v2 = ic2 + a2_ * ic1 + a3_ * v3;
    ic1 = 2.0 * v1 - ic1;
    ic2 = 2.0 * v2 - ic2;
    high = in - k_ * v1 - v2;
    return v2;
}

/// Clears the state.
void StateVariableFilter::reset() noexcept {
    ic1_ = {};
    ic2_ = {};
}

}  // namespace detail

namespace {

/// The parameters of the filter.
constexpr std::array<ParamInfo, 2> filter_params{{
    {"position", "Position", -1.0F, 1.0F, 0.0F, ParamUnit::ratio, false},
    {"resonance", "Resonance", 0.0F, 1.0F, 0.3F, ParamUnit::ratio, false},
}};

/// The knob distance from the centre where the filter is fully in.
constexpr f64 dead_zone = 0.05;

}  // namespace

/// Makes a filter at the centre position.
Filter::Filter() {
    init_params();
}

/// Gives the parameter descriptions.
std::span<const ParamInfo> Filter::params() const noexcept {
    return filter_params;
}

/// Sets the smoothing for the sample rate.
Result<void> Filter::on_prepare(const ProcessSpec& spec) {
    position_.configure(spec.sample_rate, 20.0);
    return {};
}

/// Applies a parameter change.
void Filter::on_param(usize index, f32 value) noexcept {
    if (index == position) {
        position_.set_target(value);
    } else if (index == resonance) {
        const f64 q = 0.5 * std::pow(20.0, static_cast<f64>(value));
        k_ = 1.0 / q;
        last_pos_ = 2.0;  // Recalculate on the next sample.
    }
}

/// Clears the filter and moves the knob to its target at once.
void Filter::on_reset() noexcept {
    svf_.reset();
    position_.reset(position_.target());
    last_pos_ = 2.0;
}

/// Calculates the coefficients for a position: an exponential sweep of the cutoff.
void Filter::update(f64 pos) noexcept {
    last_pos_ = pos;
    const f64 t = std::abs(pos);
    high_ = pos > 0.0;
    wet_ = std::min(t / dead_zone, 1.0);
    const f64 cutoff = high_ ? 20.0 * std::pow(400.0, t) : 20000.0 * std::pow(50.0 / 20000.0, t);
    svf_.set(spec().sample_rate, cutoff, k_);
}

/// Filters one block. Near the centre, the output is a crossfade to the dry audio, so the change
/// from low-pass to high-pass does not click.
void Filter::on_process(std::span<f32> interleaved, usize channels) noexcept {
    const usize frames = interleaved.size() / channels;
    for (usize f = 0; f < frames; ++f) {
        const f64 pos = position_.next();
        if (pos != last_pos_) {
            update(pos);
        }
        for (usize c = 0; c < channels; ++c) {
            f32& s = interleaved[f * channels + c];
            const f64 x = s;
            f64 hi = 0.0;
            const f64 lo = svf_.tick(c, x, hi);
            const f64 y = high_ ? hi : lo;
            s = static_cast<f32>(x + wet_ * (y - x));
        }
    }
}

}  // namespace dc::fx
