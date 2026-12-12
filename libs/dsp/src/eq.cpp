// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/dsp/eq.hpp>

#include <deckcast/base/types.hpp>

#include <numbers>

namespace dc::dsp {

/// Makes a flat equaliser for the sample rate.
ThreeBandEq::ThreeBandEq(f64 sample_rate, ThreeBandEqConfig config) noexcept
    : sample_rate_(sample_rate), config_(config) {
    set_gains(0.0, 0.0, 0.0);
}

/// Sets the gain of each band, in decibels.
void ThreeBandEq::set_gains(f64 low_db, f64 mid_db, f64 high_db) noexcept {
    constexpr f64 shelf_q = std::numbers::sqrt2 / 2.0;
    low_.set(make_biquad(BiquadType::low_shelf, sample_rate_, config_.low_hz, shelf_q, low_db));
    mid_.set(make_biquad(BiquadType::peaking, sample_rate_, config_.mid_hz, config_.mid_q, mid_db));
    high_.set(make_biquad(BiquadType::high_shelf, sample_rate_, config_.high_hz, shelf_q, high_db));
}

/// Clears the filter state.
void ThreeBandEq::reset() noexcept {
    low_.reset();
    mid_.reset();
    high_.reset();
}

/// Filters interleaved audio in place.
void ThreeBandEq::process(std::span<f32> interleaved, usize channels) noexcept {
    low_.process(interleaved, channels);
    mid_.process(interleaved, channels);
    high_.process(interleaved, channels);
}

/// Gives the combined magnitude response at a frequency, in decibels.
f64 ThreeBandEq::magnitude_db(f64 freq_hz) const noexcept {
    return dsp::magnitude_db(low_.coeffs(), sample_rate_, freq_hz) +
           dsp::magnitude_db(mid_.coeffs(), sample_rate_, freq_hz) +
           dsp::magnitude_db(high_.coeffs(), sample_rate_, freq_hz);
}

}  // namespace dc::dsp
