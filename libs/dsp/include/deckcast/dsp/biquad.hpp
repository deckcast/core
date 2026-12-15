// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Second-order IIR filters (biquads), with coefficients from Robert Bristow-Johnson's
/// "Cookbook formulae for audio EQ biquad filter coefficients".
/// Processing is real-time safe. Changing the coefficients is real-time safe too.

#include <deckcast/base/types.hpp>
#include <deckcast/dsp/processor.hpp>

#include <array>
#include <cstddef>
#include <span>

namespace dc::dsp {

/// The kinds of biquad filter.
enum class BiquadType { lowpass, highpass, bandpass, notch, peaking, low_shelf, high_shelf };

/// Normalised biquad coefficients (a0 is 1).
struct BiquadCoeffs {
    f64 b0{1.0};  ///< Feed-forward coefficient for x[n].
    f64 b1{0.0};  ///< Feed-forward coefficient for x[n-1].
    f64 b2{0.0};  ///< Feed-forward coefficient for x[n-2].
    f64 a1{0.0};  ///< Feedback coefficient for y[n-1].
    f64 a2{0.0};  ///< Feedback coefficient for y[n-2].
};

/// Calculates the coefficients of a filter.
/// freq_hz is the corner or centre frequency, q the quality factor, and gain_db the gain
/// for peaking and shelf filters (other types ignore it). Values outside the valid range are clamped.
[[nodiscard]] BiquadCoeffs make_biquad(BiquadType type, f64 sample_rate, f64 freq_hz, f64 q,
                                       f64 gain_db = 0.0) noexcept;

/// Gives the magnitude response of the coefficients at a frequency, in decibels.
[[nodiscard]] f64 magnitude_db(const BiquadCoeffs& c, f64 sample_rate, f64 freq_hz) noexcept;

/// A biquad filter for up to max_channels channels of interleaved audio.
/// It uses the transposed direct form II.
class Biquad {
public:
    /// The largest channel count that one filter can process.
    static constexpr usize max_channels = 8;

    /// Makes a filter that passes audio with no change.
    Biquad() = default;

    /// Sets new coefficients. The filter state is kept, so a change does not click.
    void set(const BiquadCoeffs& coeffs) noexcept { c_ = coeffs; }

    /// Gives the current coefficients.
    [[nodiscard]] const BiquadCoeffs& coeffs() const noexcept { return c_; }

    /// Clears the filter state, for example after a seek.
    void reset() noexcept;

    /// Filters interleaved audio in place. Channels above max_channels are not changed.
    void process(std::span<f32> interleaved, usize channels) noexcept;

private:
    BiquadCoeffs c_{};
    std::array<f64, max_channels> z1_{};
    std::array<f64, max_channels> z2_{};
};

static_assert(InPlaceProcessor<Biquad>, "Biquad must be an in-place processor");

}  // namespace dc::dsp
