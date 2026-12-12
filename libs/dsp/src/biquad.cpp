// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/dsp/biquad.hpp>

#include <deckcast/base/types.hpp>

#include <algorithm>
#include <cmath>
#include <complex>
#include <numbers>

namespace dc::dsp {

/// Calculates the coefficients of a filter, with the Audio EQ Cookbook formulae.
BiquadCoeffs make_biquad(BiquadType type, f64 sample_rate, f64 freq_hz, f64 q, f64 gain_db) noexcept {
    sample_rate = std::max(sample_rate, 1.0);
    freq_hz = std::clamp(freq_hz, 1.0, sample_rate * 0.499);
    q = std::max(q, 1e-3);
    const f64 a = std::pow(10.0, gain_db / 40.0);
    const f64 w0 = 2.0 * std::numbers::pi * freq_hz / sample_rate;
    const f64 cw = std::cos(w0);
    const f64 alpha = std::sin(w0) / (2.0 * q);
    const f64 sa = 2.0 * std::sqrt(a) * alpha;

    f64 b0 = 1.0, b1 = 0.0, b2 = 0.0, a0 = 1.0, a1 = 0.0, a2 = 0.0;
    switch (type) {
        case BiquadType::lowpass:
            b0 = (1.0 - cw) / 2.0, b1 = 1.0 - cw, b2 = (1.0 - cw) / 2.0;
            a0 = 1.0 + alpha, a1 = -2.0 * cw, a2 = 1.0 - alpha;
            break;
        case BiquadType::highpass:
            b0 = (1.0 + cw) / 2.0, b1 = -(1.0 + cw), b2 = (1.0 + cw) / 2.0;
            a0 = 1.0 + alpha, a1 = -2.0 * cw, a2 = 1.0 - alpha;
            break;
        case BiquadType::bandpass:  // Constant 0 dB peak gain.
            b0 = alpha, b1 = 0.0, b2 = -alpha;
            a0 = 1.0 + alpha, a1 = -2.0 * cw, a2 = 1.0 - alpha;
            break;
        case BiquadType::notch:
            b0 = 1.0, b1 = -2.0 * cw, b2 = 1.0;
            a0 = 1.0 + alpha, a1 = -2.0 * cw, a2 = 1.0 - alpha;
            break;
        case BiquadType::peaking:
            b0 = 1.0 + alpha * a, b1 = -2.0 * cw, b2 = 1.0 - alpha * a;
            a0 = 1.0 + alpha / a, a1 = -2.0 * cw, a2 = 1.0 - alpha / a;
            break;
        case BiquadType::low_shelf:
            b0 = a * ((a + 1.0) - (a - 1.0) * cw + sa);
            b1 = 2.0 * a * ((a - 1.0) - (a + 1.0) * cw);
            b2 = a * ((a + 1.0) - (a - 1.0) * cw - sa);
            a0 = (a + 1.0) + (a - 1.0) * cw + sa;
            a1 = -2.0 * ((a - 1.0) + (a + 1.0) * cw);
            a2 = (a + 1.0) + (a - 1.0) * cw - sa;
            break;
        case BiquadType::high_shelf:
            b0 = a * ((a + 1.0) + (a - 1.0) * cw + sa);
            b1 = -2.0 * a * ((a - 1.0) + (a + 1.0) * cw);
            b2 = a * ((a + 1.0) + (a - 1.0) * cw - sa);
            a0 = (a + 1.0) - (a - 1.0) * cw + sa;
            a1 = 2.0 * ((a - 1.0) - (a + 1.0) * cw);
            a2 = (a + 1.0) - (a - 1.0) * cw - sa;
            break;
    }
    return BiquadCoeffs{b0 / a0, b1 / a0, b2 / a0, a1 / a0, a2 / a0};
}

/// Gives the magnitude response of the coefficients at a frequency, in decibels.
f64 magnitude_db(const BiquadCoeffs& c, f64 sample_rate, f64 freq_hz) noexcept {
    const f64 w = 2.0 * std::numbers::pi * freq_hz / sample_rate;
    const std::complex<f64> z1 = std::polar(1.0, -w);
    const std::complex<f64> z2 = z1 * z1;
    const std::complex<f64> h = (c.b0 + c.b1 * z1 + c.b2 * z2) / (1.0 + c.a1 * z1 + c.a2 * z2);
    return 20.0 * std::log10(std::max(std::abs(h), 1e-12));
}

/// Clears the filter state.
void Biquad::reset() noexcept {
    z1_.fill(0.0);
    z2_.fill(0.0);
}

/// Filters interleaved audio in place.
void Biquad::process(std::span<f32> interleaved, usize channels) noexcept {
    if (channels == 0) {
        return;
    }
    const usize active = std::min(channels, max_channels);
    const usize frames = interleaved.size() / channels;
    for (usize f = 0; f < frames; ++f) {
        f32* frame = interleaved.data() + f * channels;
        for (usize ch = 0; ch < active; ++ch) {
            const f64 x = frame[ch];
            const f64 y = c_.b0 * x + z1_[ch];
            z1_[ch] = c_.b1 * x - c_.a1 * y + z2_[ch];
            z2_[ch] = c_.b2 * x - c_.a2 * y;
            frame[ch] = static_cast<f32>(y);
        }
    }
}

}  // namespace dc::dsp
