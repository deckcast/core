// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Dither and noise shaping for the reduction of float audio to 16 or 24 bits, for example before a
/// CD is written. Processing is real-time safe.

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
    explicit Dither(int bits = 16, NoiseShaping shaping = NoiseShaping::none, std::uint64_t seed = 1) noexcept;

    /// Clears the error filters. The random sequence continues.
    void reset() noexcept;

    /// Dithers and quantises interleaved audio in place.
    void process(std::span<float> interleaved, std::size_t channels) noexcept;

    /// Gives the size of one LSB, as a float sample.
    [[nodiscard]] double lsb() const noexcept { return lsb_; }

private:
    /// Gives a uniform random value in [-0.5, 0.5).
    double uniform() noexcept;

    double lsb_;
    double max_;
    double min_;
    NoiseShaping shaping_;
    std::uint64_t state_;
    std::array<std::array<double, 5>, 8> errors_{};  // The last errors of each channel, newest first.
};

/// Converts float samples that are multiples of 1/32768 (for example after a 16-bit Dither) to 16-bit
/// integers, with clipping. The spans must have the same size.
void float_to_int16(std::span<const float> input, std::span<std::int16_t> output) noexcept;

}  // namespace dc::dsp
