// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/dsp/dither.hpp>

#include <deckcast/base/types.hpp>

#include <algorithm>
#include <cmath>

namespace dc::dsp {

namespace {

/// The error feedback coefficients of the noise shaping filters, newest error first.
/// "Improved E-weighted" 5-tap filter: S. P. Lipshitz, R. A. Wannamaker, J. Vanderkooy, "Minimally
/// audible noise shaping", J. Audio Eng. Soc. 39 (11), 1991.
constexpr std::array<f64, 5> lipshitz_taps{2.033, -2.165, 1.959, -1.590, 0.6149};

/// The first-order filter: the error of the last sample.
constexpr std::array<f64, 5> first_order_taps{1.0, 0.0, 0.0, 0.0, 0.0};

}  // namespace

/// Makes a dither for a bit depth.
Dither::Dither(int bits, NoiseShaping shaping, u64 seed) noexcept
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
f64 Dither::uniform() noexcept {
    state_ ^= state_ >> 12U;
    state_ ^= state_ << 25U;
    state_ ^= state_ >> 27U;
    const u64 value = state_ * 0x2545F4914F6CDD1DULL;
    return static_cast<f64>(value >> 11U) * 0x1.0p-53 - 0.5;
}

/// Dithers and quantises interleaved audio in place.
void Dither::process(std::span<f32> interleaved, usize channels) noexcept {
    if (channels == 0) {
        return;
    }
    const usize used = std::min<usize>(channels, 8);
    const std::array<f64, 5>* taps = nullptr;
    if (shaping_ == NoiseShaping::first_order) {
        taps = &first_order_taps;
    } else if (shaping_ == NoiseShaping::lipshitz) {
        taps = &lipshitz_taps;
    }
    const usize frames = interleaved.size() / channels;
    for (usize f = 0; f < frames; ++f) {
        for (usize c = 0; c < used; ++c) {
            f32& sample = interleaved[f * channels + c];
            auto& errors = errors_[c];
            f64 wanted = static_cast<f64>(sample);
            if (taps != nullptr) {
                for (usize k = 0; k < 5; ++k) {
                    wanted -= (*taps)[k] * errors[k];
                }
            }
            const f64 dither = (uniform() + uniform()) * lsb_;
            f64 quantised = std::round((wanted + dither) / lsb_) * lsb_;
            quantised = std::clamp(quantised, min_, max_);
            if (taps != nullptr) {
                // The error is limited, so that a clipped sample does not make the filter unstable.
                const f64 error = std::clamp(quantised - wanted, -4.0 * lsb_, 4.0 * lsb_);
                std::copy_backward(errors.begin(), errors.end() - 1, errors.end());
                errors[0] = error;
            }
            sample = static_cast<f32>(quantised);
        }
    }
}

/// Converts float samples to 16-bit integers, with clipping.
void float_to_int16(std::span<const f32> input, std::span<s16> output) noexcept {
    const usize n = std::min(input.size(), output.size());
    for (usize i = 0; i < n; ++i) {
        const f64 value = std::round(static_cast<f64>(input[i]) * 32768.0);
        output[i] = static_cast<s16>(std::clamp(value, -32768.0, 32767.0));
    }
}

}  // namespace dc::dsp
