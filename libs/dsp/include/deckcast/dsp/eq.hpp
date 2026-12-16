// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A three-band equaliser for a mixer channel: low shelf, mid peak and high shelf.
/// Processing is real-time safe.

#include <deckcast/dsp/biquad.hpp>

#include <deckcast/base/types.hpp>
#include <deckcast/dsp/processor.hpp>

#include <cstddef>
#include <span>

namespace dc::dsp {

/// Corner frequencies and the mid Q of a three-band equaliser.
/// The product chooses these values. The defaults are only a starting point.
struct ThreeBandEqConfig {
    f64 low_hz{100.0};    ///< Corner frequency of the low shelf.
    f64 mid_hz{1000.0};   ///< Centre frequency of the mid peak.
    f64 mid_q{0.7};       ///< Quality factor of the mid peak.
    f64 high_hz{8000.0};  ///< Corner frequency of the high shelf.
};

/// Three filters in series. Each band has a gain in decibels; 0 dB passes the band with no change.
class ThreeBandEq {
public:
    /// Makes a flat equaliser for the sample rate.
    explicit ThreeBandEq(f64 sample_rate, ThreeBandEqConfig config = {}) noexcept;

    /// Sets the gain of each band, in decibels.
    void set_gains(f64 low_db, f64 mid_db, f64 high_db) noexcept;

    /// Clears the filter state.
    void reset() noexcept;

    /// Filters interleaved audio in place.
    void process(std::span<f32> interleaved, usize channels) noexcept;

    /// Gives the combined magnitude response at a frequency, in decibels.
    [[nodiscard]] f64 magnitude_db(f64 freq_hz) const noexcept;

private:
    f64 sample_rate_;
    ThreeBandEqConfig config_;
    Biquad low_;
    Biquad mid_;
    Biquad high_;
};

static_assert(InPlaceProcessor<ThreeBandEq>, "ThreeBandEq must be an in-place processor");

}  // namespace dc::dsp
