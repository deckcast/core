// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A three-band equaliser for a mixer channel: low shelf, mid peak and high shelf.
/// Processing is real-time safe.

#include <deckcast/dsp/biquad.hpp>

#include <cstddef>
#include <span>

namespace dc::dsp {

/// Corner frequencies and the mid Q of a three-band equaliser.
/// The product chooses these values. The defaults are only a starting point.
struct ThreeBandEqConfig {
    double low_hz{100.0};    ///< Corner frequency of the low shelf.
    double mid_hz{1000.0};   ///< Centre frequency of the mid peak.
    double mid_q{0.7};       ///< Quality factor of the mid peak.
    double high_hz{8000.0};  ///< Corner frequency of the high shelf.
};

/// Three filters in series. Each band has a gain in decibels; 0 dB passes the band with no change.
class ThreeBandEq {
public:
    /// Makes a flat equaliser for the sample rate.
    explicit ThreeBandEq(double sample_rate, ThreeBandEqConfig config = {}) noexcept;

    /// Sets the gain of each band, in decibels.
    void set_gains(double low_db, double mid_db, double high_db) noexcept;

    /// Clears the filter state.
    void reset() noexcept;

    /// Filters interleaved audio in place.
    void process(std::span<float> interleaved, std::size_t channels) noexcept;

    /// Gives the combined magnitude response at a frequency, in decibels.
    [[nodiscard]] double magnitude_db(double freq_hz) const noexcept;

private:
    double sample_rate_;
    ThreeBandEqConfig config_;
    Biquad low_;
    Biquad mid_;
    Biquad high_;
};

}  // namespace dc::dsp
