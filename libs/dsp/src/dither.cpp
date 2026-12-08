// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/dsp/dither.hpp>

#include <algorithm>
#include <cmath>

namespace dc::dsp {

namespace {

/// The error feedback coefficients of the noise shaping filters, newest error first.
/// "Improved E-weighted" 5-tap filter: S. P. Lipshitz, R. A. Wannamaker, J. Vanderkooy, "Minimally
/// audible noise shaping", J. Audio Eng. Soc. 39 (11), 1991.
constexpr std::array<double, 5> lipshitz_taps{2.033, -2.165, 1.959, -1.590, 0.6149};

/// The first-order filter: the error of the last sample.
constexpr std::array<double, 5> first_order_taps{1.0, 0.0, 0.0, 0.0, 0.0};

}  // namespace

/// Makes a dither for a bit depth.
Dither::Dither(int bits, NoiseShaping shaping, std::uint64_t seed) noexcept
    : lsb_(std::ldexp(1.0, -(std::clamp(bits, 8, 24) - 1))),
      max_(1.0 - lsb_),
      min_(-1.0),
      shaping_(shaping),
      state_(seed == 0 ? 0x9E3779B97F4A7C15ULL : seed) {}

/// Clears the error filters.
void Dither::reset() noexcept {
    for (auto& channel : errors_) {
        channel.fill(0.0);
    }
}

/// Gives a uniform random value in [-0.5, 0.5) (xorshift64*).
double Dither::uniform() noexcept {
    state_ ^= state_ >> 12U;
    state_ ^= state_ << 25U;
    state_ ^= state_ >> 27U;
    const std::uint64_t value = state_ * 0x2545F4914F6CDD1DULL;
    return static_cast<double>(value >> 11U) * 0x1.0p-53 - 0.5;
}

/// Dithers and quantises interleaved audio in place.
void Dither::process(std::span<float> interleaved, std::size_t channels) noexcept {
    if (channels == 0) {
        return;
    }
    const std::size_t used = std::min<std::size_t>(channels, 8);
    const std::array<double, 5>* taps = nullptr;
    if (shaping_ == NoiseShaping::first_order) {
        taps = &first_order_taps;
    } else if (shaping_ == NoiseShaping::lipshitz) {
        taps = &lipshitz_taps;
    }
    const std::size_t frames = interleaved.size() / channels;
    for (std::size_t f = 0; f < frames; ++f) {
        for (std::size_t c = 0; c < used; ++c) {
            float& sample = interleaved[f * channels + c];
            auto& errors = errors_[c];
            double wanted = static_cast<double>(sample);
            if (taps != nullptr) {
                for (std::size_t k = 0; k < 5; ++k) {
                    wanted -= (*taps)[k] * errors[k];
                }
            }
            const double dither = (uniform() + uniform()) * lsb_;
            double quantised = std::round((wanted + dither) / lsb_) * lsb_;
            quantised = std::clamp(quantised, min_, max_);
            if (taps != nullptr) {
                // The error is limited, so that a clipped sample does not make the filter unstable.
                const double error = std::clamp(quantised - wanted, -4.0 * lsb_, 4.0 * lsb_);
                std::copy_backward(errors.begin(), errors.end() - 1, errors.end());
                errors[0] = error;
            }
            sample = static_cast<float>(quantised);
        }
    }
}

/// Converts float samples to 16-bit integers, with clipping.
void float_to_int16(std::span<const float> input, std::span<std::int16_t> output) noexcept {
    const std::size_t n = std::min(input.size(), output.size());
    for (std::size_t i = 0; i < n; ++i) {
        const double value = std::round(static_cast<double>(input[i]) * 32768.0);
        output[i] = static_cast<std::int16_t>(std::clamp(value, -32768.0, 32767.0));
    }
}

}  // namespace dc::dsp
