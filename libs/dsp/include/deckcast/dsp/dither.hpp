// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Dither and noise shaping for the reduction of float audio to 16 or 24 bits, for example before a
/// CD is written. Processing is real-time safe.

#include <deckcast/base/types.hpp>
#include <deckcast/dsp/processor.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace dc::dsp {

/// The noise shaping of a Dither.
enum class NoiseShaping {
    none,         ///< Flat TPDF dither: white noise at about -98 dBFS RMS for 16 bits.
    first_order,  ///< A first-order error feedback filter: less noise below about 10 kHz.
    lipshitz,     ///< The 5-tap "improved E-weighted" filter of Lipshitz, Wannamaker and Vanderkooy, for 44.1 kHz.
};

/// Reduces float audio to a bit depth with TPDF dither (two uniform random values, ±1 LSB peak) and
/// optional noise shaping. The output samples are exact multiples of one LSB, in the range of the
/// bit depth, so a later conversion to integers is exact. It processes up to 8 channels.
class Dither {
public:
    /// Makes a dither for 8 to 24 bits. The seed makes the noise repeatable.
    explicit Dither(int bits = 16, NoiseShaping shaping = NoiseShaping::none, u64 seed = 1) noexcept;

    /// Clears the error filters. The random sequence continues.
    void reset() noexcept;

    /// Dithers and quantises interleaved audio in place.
    void process(std::span<f32> interleaved, usize channels) noexcept;

    /// Gives the size of one LSB, as a float sample.
    [[nodiscard]] f64 lsb() const noexcept { return lsb_; }

private:
    /// Gives a uniform random value in [-0.5, 0.5).
    f64 uniform() noexcept;

    f64 lsb_;
    f64 max_;
    f64 min_;
    NoiseShaping shaping_;
    u64 state_;
    std::array<std::array<f64, 5>, 8> errors_{};  // The last errors of each channel, newest first.
};

static_assert(InPlaceProcessor<Dither>, "Dither must be an in-place processor");

/// Converts float samples that are multiples of 1/32768 (for example after a 16-bit Dither) to 16-bit
/// integers, with clipping. The spans must have the same size.
void float_to_int16(std::span<const f32> input, std::span<s16> output) noexcept;

}  // namespace dc::dsp
