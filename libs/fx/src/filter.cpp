// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/fx/effects.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace dc::fx {

namespace detail {

/// Sets the time constant in milliseconds at a sample rate.
void Smoother::configure(double sample_rate, double time_ms) noexcept {
    const double samples = time_ms * 0.001 * sample_rate;
    coeff_ = samples <= 1.0 ? 1.0 : 1.0 - std::exp(-1.0 / samples);
}

/// Moves one step and gives the new value.
double Smoother::next() noexcept {
    if (value_ != target_) {
        value_ += coeff_ * (target_ - value_);
        if (std::abs(target_ - value_) < 1e-5) {
            value_ = target_;
        }
    }
    return value_;
}

/// Sets the cutoff and the damping, with the trapezoidal integrator gain g = tan(pi * fc / fs).
void StateVariableFilter::set(double sample_rate, double cutoff_hz, double k) noexcept {
    const double fc = std::clamp(cutoff_hz, 10.0, 0.45 * sample_rate);
    const double g = std::tan(std::numbers::pi * fc / sample_rate);
    k_ = k;
    a1_ = 1.0 / (1.0 + g * (g + k));
    a2_ = g * a1_;
    a3_ = g * a2_;
}

/// Filters one sample of a channel and gives the low-pass and high-pass outputs.
double StateVariableFilter::tick(std::size_t channel, double in, double& high) noexcept {
    double& ic1 = ic1_[channel];
    double& ic2 = ic2_[channel];
    const double v3 = in - ic2;
    const double v1 = a1_ * ic1 + a2_ * v3;
    const double v2 = ic2 + a2_ * ic1 + a3_ * v3;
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
constexpr double dead_zone = 0.05;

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
void Filter::on_param(std::size_t index, float value) noexcept {
    if (index == position) {
        position_.set_target(value);
    } else if (index == resonance) {
        const double q = 0.5 * std::pow(20.0, static_cast<double>(value));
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
void Filter::update(double pos) noexcept {
    last_pos_ = pos;
    const double t = std::abs(pos);
    high_ = pos > 0.0;
    wet_ = std::min(t / dead_zone, 1.0);
    const double cutoff = high_ ? 20.0 * std::pow(400.0, t) : 20000.0 * std::pow(50.0 / 20000.0, t);
    svf_.set(spec().sample_rate, cutoff, k_);
}

/// Filters one block. Near the centre, the output is a crossfade to the dry audio, so the change
/// from low-pass to high-pass does not click.
void Filter::on_process(std::span<float> interleaved, std::size_t channels) noexcept {
    const std::size_t frames = interleaved.size() / channels;
    for (std::size_t f = 0; f < frames; ++f) {
        const double pos = position_.next();
        if (pos != last_pos_) {
            update(pos);
        }
        for (std::size_t c = 0; c < channels; ++c) {
            float& s = interleaved[f * channels + c];
            const double x = s;
            double hi = 0.0;
            const double lo = svf_.tick(c, x, hi);
            const double y = high_ ? hi : lo;
            s = static_cast<float>(x + wet_ * (y - x));
        }
    }
}

}  // namespace dc::fx
