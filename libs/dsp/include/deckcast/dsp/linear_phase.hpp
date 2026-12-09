// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Linear-phase FIR filters: the design of a filter from a magnitude response, a streaming FFT
/// convolver, and an offline filter that removes the delay of the filter.

#include <deckcast/base/result.hpp>
#include <deckcast/dsp/fft.hpp>

#include <complex>
#include <cstddef>
#include <functional>
#include <span>
#include <vector>

namespace dc::dsp {

/// Gives the gain of a filter (linear, not in decibels) at a frequency in Hz.
using GainFunction = std::function<double(double freq_hz)>;

/// Designs a linear-phase FIR filter with a magnitude response that follows a gain function. The
/// filter has an odd number of taps and is symmetric, so its delay is (taps - 1) / 2 samples at all
/// frequencies. The design samples the gain on a dense frequency grid, makes a zero-phase impulse
/// response with an inverse FFT, and shortens it with a Blackman window. More taps give a better
/// match at low frequencies. It fails with invalid_argument when taps is even or less than 3, or
/// when the sample rate is not positive.
[[nodiscard]] Result<std::vector<float>> design_linear_phase_fir(const GainFunction& gain, double sample_rate,
                                                                 std::size_t taps);

/// Gives a number of taps for a linear-phase EQ: an odd number large enough for a band at the
/// lowest frequency, from 1025 to 65537 taps.
[[nodiscard]] std::size_t linear_phase_taps_for(double sample_rate, double lowest_freq_hz) noexcept;

/// Convolves one channel with a long FIR filter by FFT (overlap-add). Each call takes one block of a
/// fixed size. The output is the full convolution, with the delay of the filter. Processing is real-
/// time safe: create() allocates all memory.
class FirConvolver {
public:
    /// Makes a convolver for a filter and a block size. It fails with invalid_argument for an empty
    /// filter or a block size of 0.
    [[nodiscard]] static Result<FirConvolver> create(std::span<const float> taps, std::size_t block_size);

    /// Gives the block size.
    [[nodiscard]] std::size_t block_size() const noexcept { return block_; }

    /// Filters one block in place. A span of another size than block_size() is not changed.
    void process(std::span<float> block) noexcept;

    /// Clears the tail of the previous blocks.
    void reset() noexcept;

private:
    /// Makes a convolver from its parts. Use create().
    FirConvolver(RealFft fft, std::vector<std::complex<float>> response, std::size_t block);

    RealFft fft_;
    std::vector<std::complex<float>> response_;  ///< The FFT of the filter.
    std::vector<std::complex<float>> spectrum_;  ///< The FFT of the current block.
    std::vector<float> frame_;                   ///< The padded block, and then the convolution of the block.
    std::vector<float> tail_;                    ///< The part of the earlier convolutions that is still to come.
    std::size_t block_;
};

/// Filters interleaved audio offline with a linear-phase FIR filter, and removes the delay of the
/// filter, so that the output has the same length and timing as the input. The filter must have an
/// odd number of taps. It fails with invalid_argument for an even number of taps or for 0 channels.
[[nodiscard]] Result<void> filter_linear_phase(std::span<float> interleaved, std::size_t channels,
                                               std::span<const float> taps);

}  // namespace dc::dsp
