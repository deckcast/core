// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
//
// The reverb follows the public-domain Freeverb design by Jezar at Dreampoint: the delay lengths,
// the gains and the stereo spread are the published values for 44.1 kHz, scaled to the sample rate.
#include <deckcast/fx/effects.hpp>

#include <algorithm>
#include <cmath>

namespace dc::fx {

namespace {

/// The parameters of the reverb.
constexpr std::array<ParamInfo, 5> reverb_params{{
    {"size", "Size", 0.0F, 1.0F, 0.6F, ParamUnit::ratio, false},
    {"damping", "Damping", 0.0F, 1.0F, 0.5F, ParamUnit::ratio, false},
    {"width", "Width", 0.0F, 1.0F, 1.0F, ParamUnit::ratio, false},
    {"wet", "Wet", 0.0F, 1.0F, 0.3F, ParamUnit::ratio, false},
    {"send", "Send", 0.0F, 1.0F, 1.0F, ParamUnit::ratio, false},
}};

/// The comb filter lengths at 44.1 kHz.
constexpr std::array<std::size_t, 8> comb_lengths{1116, 1188, 1277, 1356, 1422, 1491, 1557, 1617};

/// The all-pass filter lengths at 44.1 kHz.
constexpr std::array<std::size_t, 4> allpass_lengths{556, 441, 341, 225};

/// The extra length of the right channel lines at 44.1 kHz.
constexpr std::size_t stereo_spread = 23;

/// The input gain into the combs.
constexpr float input_gain = 0.015F;

/// The output gain of the wet signal.
constexpr float wet_scale = 3.0F;

/// Scales a length at 44.1 kHz to a sample rate.
std::size_t scaled(std::size_t length, double sample_rate) noexcept {
    return std::max<std::size_t>(
        1, static_cast<std::size_t>(std::lround(static_cast<double>(length) * sample_rate / 44100.0)));
}

}  // namespace

/// Makes a medium room.
Reverb::Reverb() {
    init_params();
}

/// Gives the parameter descriptions.
std::span<const ParamInfo> Reverb::params() const noexcept {
    return reverb_params;
}

/// Allocates the comb and all-pass filters for the sample rate.
Result<void> Reverb::on_prepare(const ProcessSpec& spec) {
    for (std::size_t c = 0; c < max_channels; ++c) {
        const std::size_t spread = c == 0 ? 0 : stereo_spread;
        const bool used = c < spec.channels;
        for (std::size_t i = 0; i < combs_[c].size(); ++i) {
            combs_[c][i].buffer.assign(used ? scaled(comb_lengths[i] + spread, spec.sample_rate) : 0, 0.0F);
        }
        for (std::size_t i = 0; i < allpasses_[c].size(); ++i) {
            allpasses_[c][i].buffer.assign(used ? scaled(allpass_lengths[i] + spread, spec.sample_rate) : 0, 0.0F);
        }
    }
    wet_.configure(spec.sample_rate, 10.0);
    send_.configure(spec.sample_rate, 10.0);
    return {};
}

/// Applies a parameter change.
void Reverb::on_param(std::size_t index, float value) noexcept {
    switch (index) {
        case size: feedback_ = value * 0.28F + 0.7F; break;
        case damping: damp_ = value * 0.4F; break;
        case width: width_ = value; break;
        case wet: wet_.set_target(value); break;
        case send: send_.set_target(value); break;
        default: break;
    }
}

/// Clears the filters.
void Reverb::on_reset() noexcept {
    for (auto& channel : combs_) {
        for (auto& comb : channel) {
            std::fill(comb.buffer.begin(), comb.buffer.end(), 0.0F);
            comb.index = 0;
            comb.store = 0.0F;
        }
    }
    for (auto& channel : allpasses_) {
        for (auto& ap : channel) {
            std::fill(ap.buffer.begin(), ap.buffer.end(), 0.0F);
            ap.index = 0;
        }
    }
    wet_.reset(wet_.target());
    send_.reset(send_.target());
}

/// Gives the reverb of one input sample for one channel: the sum of the combs, then the all-passes.
float Reverb::tick(std::size_t channel, float in) noexcept {
    float out = 0.0F;
    for (Comb& comb : combs_[channel]) {
        const float y = comb.buffer[comb.index];
        comb.store = y * (1.0F - damp_) + comb.store * damp_;
        comb.buffer[comb.index] = in + comb.store * feedback_;
        comb.index = comb.index + 1 < comb.buffer.size() ? comb.index + 1 : 0;
        out += y;
    }
    for (AllPass& ap : allpasses_[channel]) {
        const float y = ap.buffer[ap.index];
        ap.buffer[ap.index] = out + y * 0.5F;
        ap.index = ap.index + 1 < ap.buffer.size() ? ap.index + 1 : 0;
        out = y - out;
    }
    return out;
}

/// Processes one block. The dry signal is kept and the reverb is added at the wet level.
void Reverb::on_process(std::span<float> interleaved, std::size_t channels) noexcept {
    const std::size_t frames = interleaved.size() / channels;
    for (std::size_t f = 0; f < frames; ++f) {
        const auto w = static_cast<float>(wet_.next()) * wet_scale;
        const auto s = static_cast<float>(send_.next());
        float* frame = &interleaved[f * channels];
        if (channels == 1) {
            frame[0] += w * tick(0, frame[0] * s * input_gain);
            continue;
        }
        const float in = (frame[0] + frame[1]) * s * input_gain;
        const float left = tick(0, in);
        const float right = tick(1, in);
        const float wet1 = w * (width_ * 0.5F + 0.5F);
        const float wet2 = w * ((1.0F - width_) * 0.5F);
        frame[0] += left * wet1 + right * wet2;
        frame[1] += right * wet1 + left * wet2;
    }
}

}  // namespace dc::fx
