// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/dsp/biquad.hpp>

#include <algorithm>
#include <cmath>
#include <complex>
#include <numbers>

namespace dc::dsp {

/// Calculates the coefficients of a filter, with the Audio EQ Cookbook formulae.
BiquadCoeffs make_biquad(BiquadType type, double sample_rate, double freq_hz, double q, double gain_db) noexcept {
    sample_rate = std::max(sample_rate, 1.0);
    freq_hz = std::clamp(freq_hz, 1.0, sample_rate * 0.499);
    q = std::max(q, 1e-3);
    const double a = std::pow(10.0, gain_db / 40.0);
    const double w0 = 2.0 * std::numbers::pi * freq_hz / sample_rate;
    const double cw = std::cos(w0);
    const double alpha = std::sin(w0) / (2.0 * q);
    const double sa = 2.0 * std::sqrt(a) * alpha;

    double b0 = 1.0, b1 = 0.0, b2 = 0.0, a0 = 1.0, a1 = 0.0, a2 = 0.0;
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
double magnitude_db(const BiquadCoeffs& c, double sample_rate, double freq_hz) noexcept {
    const double w = 2.0 * std::numbers::pi * freq_hz / sample_rate;
    const std::complex<double> z1 = std::polar(1.0, -w);
    const std::complex<double> z2 = z1 * z1;
    const std::complex<double> h = (c.b0 + c.b1 * z1 + c.b2 * z2) / (1.0 + c.a1 * z1 + c.a2 * z2);
    return 20.0 * std::log10(std::max(std::abs(h), 1e-12));
}

/// Clears the filter state.
void Biquad::reset() noexcept {
    z1_.fill(0.0);
    z2_.fill(0.0);
}

/// Filters interleaved audio in place.
void Biquad::process(std::span<float> interleaved, std::size_t channels) noexcept {
    if (channels == 0) {
        return;
    }
    const std::size_t active = std::min(channels, max_channels);
    const std::size_t frames = interleaved.size() / channels;
    for (std::size_t f = 0; f < frames; ++f) {
        float* frame = interleaved.data() + f * channels;
        for (std::size_t ch = 0; ch < active; ++ch) {
            const double x = frame[ch];
            const double y = c_.b0 * x + z1_[ch];
            z1_[ch] = c_.b1 * x - c_.a1 * y + z2_[ch];
            z2_[ch] = c_.b2 * x - c_.a2 * y;
            frame[ch] = static_cast<float>(y);
        }
    }
}

}  // namespace dc::dsp
