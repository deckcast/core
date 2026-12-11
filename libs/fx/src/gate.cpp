// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/fx/effects.hpp>

#include <algorithm>
#include <cmath>

namespace dc::fx {

namespace {

/// The parameters of the gate.
constexpr std::array<ParamInfo, 5> gate_params{{
    {"step", "Step", 0.0625F, 1.0F, 0.25F, ParamUnit::beats, false},
    {"duty", "Duty", 0.05F, 1.0F, 0.5F, ParamUnit::ratio, false},
    {"depth", "Depth", 0.0F, 1.0F, 1.0F, ParamUnit::ratio, false},
    {"smooth", "Smooth", 0.5F, 20.0F, 3.0F, ParamUnit::ms, false},
    {"pattern", "Pattern", 0.0F, 65535.0F, 65535.0F, ParamUnit::pattern, true},
}};

/// The number of steps in a pattern.
constexpr long long pattern_steps = 16;

/// The parameters of the bitcrusher.
constexpr std::array<ParamInfo, 3> crusher_params{{
    {"bits", "Bits", 1.0F, 24.0F, 8.0F, ParamUnit::bits, true},
    {"downsample", "Downsample", 1.0F, 64.0F, 4.0F, ParamUnit::none, true},
    {"mix", "Mix", 0.0F, 1.0F, 1.0F, ParamUnit::ratio, false},
}};

}  // namespace

/// Makes a gate of sixteenth notes with all steps open.
Gate::Gate() {
    init_params();
}

/// Gives the parameter descriptions.
std::span<const ParamInfo> Gate::params() const noexcept {
    return gate_params;
}

/// Sets the smoothing for the sample rate.
Result<void> Gate::on_prepare(const ProcessSpec& spec) {
    gain_.configure(spec.sample_rate, param(smooth));
    return {};
}

/// Applies a parameter change.
void Gate::on_param(std::size_t index, float value) noexcept {
    switch (index) {
        case step: step_ = value; break;
        case duty: duty_ = value; break;
        case depth: depth_ = value; break;
        case smooth: gain_.configure(spec().sample_rate, value); break;
        case pattern: pattern_ = static_cast<unsigned>(value) & 0xFFFFU; break;
        default: break;
    }
}

/// Clears the smoothing: the gain jumps to the value of the current beat position.
void Gate::on_reset() noexcept {
    gain_.reset(gain_at(clock().beat()));
}

/// Gives the gain that a beat position gets, with no smoothing.
float Gate::gain_at(double beat) const noexcept {
    const double s = beat / step_;
    const double whole = std::floor(s);
    const auto index = static_cast<long long>(whole) % pattern_steps;
    const auto bit = static_cast<unsigned>(index < 0 ? index + pattern_steps : index);
    const bool open = ((pattern_ >> bit) & 1U) != 0 && (s - whole) < duty_;
    return static_cast<float>(open ? 1.0 : 1.0 - depth_);
}

/// Processes one block: each frame gets the smoothed gain of its beat position.
void Gate::on_process(std::span<float> interleaved, std::size_t channels) noexcept {
    const std::size_t frames = interleaved.size() / channels;
    const double beat0 = clock().beat();
    const double per_frame = clock().beats_per_frame();
    for (std::size_t f = 0; f < frames; ++f) {
        gain_.set_target(gain_at(beat0 + static_cast<double>(f) * per_frame));
        const auto g = static_cast<float>(gain_.next());
        for (std::size_t c = 0; c < channels; ++c) {
            interleaved[f * channels + c] *= g;
        }
    }
}

/// Makes an 8-bit crusher that holds each sample for 4 frames.
Bitcrusher::Bitcrusher() {
    init_params();
}

/// Gives the parameter descriptions.
std::span<const ParamInfo> Bitcrusher::params() const noexcept {
    return crusher_params;
}

/// Sets the smoothing for the sample rate.
Result<void> Bitcrusher::on_prepare(const ProcessSpec& spec) {
    mix_.configure(spec.sample_rate, 10.0);
    return {};
}

/// Applies a parameter change.
void Bitcrusher::on_param(std::size_t index, float value) noexcept {
    switch (index) {
        case bits: levels_ = std::ldexp(1.0F, static_cast<int>(value) - 1); break;
        case downsample: hold_ = std::max<std::size_t>(1, static_cast<std::size_t>(value)); break;
        case mix: mix_.set_target(value); break;
        default: break;
    }
}

/// Clears the held samples.
void Bitcrusher::on_reset() noexcept {
    held_ = {};
    counter_ = 0;
    mix_.reset(mix_.target());
}

/// Processes one block: it takes a new sample each hold_ frames and rounds it to the bit depth.
void Bitcrusher::on_process(std::span<float> interleaved, std::size_t channels) noexcept {
    const std::size_t frames = interleaved.size() / channels;
    for (std::size_t f = 0; f < frames; ++f) {
        const auto m = static_cast<float>(mix_.next());
        float* frame = &interleaved[f * channels];
        if (counter_ == 0) {
            for (std::size_t c = 0; c < channels; ++c) {
                const float x = std::clamp(frame[c], -1.0F, 1.0F);
                held_[c] = std::round(x * levels_) / levels_;
            }
        }
        counter_ = counter_ + 1 < hold_ ? counter_ + 1 : 0;
        for (std::size_t c = 0; c < channels; ++c) {
            frame[c] += m * (held_[c] - frame[c]);
        }
    }
}

}  // namespace dc::fx
