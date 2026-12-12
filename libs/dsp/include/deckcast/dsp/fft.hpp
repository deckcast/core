// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Fast Fourier transform of real signals, through PFFFT, and window functions.

#include <deckcast/base/result.hpp>

#include <deckcast/base/types.hpp>

#include <complex>
#include <cstddef>
#include <memory>
#include <span>
#include <vector>

namespace dc::dsp {

/// A forward and inverse FFT of real signals of one size. Transforms are real-time safe: they
/// use memory that create() allocates. One object must not transform on two threads at the same
/// time; make one object for each thread.
class RealFft {
public:
    /// Tells if PFFFT supports a size: a multiple of 32 whose only prime factors are 2, 3 and 5.
    [[nodiscard]] static bool valid_size(usize size) noexcept;

    /// Gives the smallest valid size that is equal to or more than a size.
    [[nodiscard]] static usize next_valid_size(usize size) noexcept;

    /// Makes an FFT of a size. It fails with invalid_argument for a size that is not valid.
    [[nodiscard]] static Result<RealFft> create(usize size);

    /// Releases the FFT.
    ~RealFft();

    /// Moves an FFT.
    RealFft(RealFft&& other) noexcept;

    /// Moves an FFT into this one.
    RealFft& operator=(RealFft&& other) noexcept;

    RealFft(const RealFft&) = delete;
    RealFft& operator=(const RealFft&) = delete;

    /// Gives the size (the count of real samples).
    [[nodiscard]] usize size() const noexcept;

    /// Transforms size() real samples into size() / 2 + 1 complex bins, from 0 Hz to the Nyquist
    /// frequency. The result is not scaled. Spans of the wrong size are not used.
    void forward(std::span<const f32> input, std::span<std::complex<f32>> output) noexcept;

    /// Transforms size() / 2 + 1 complex bins into size() real samples. The result is scaled by
    /// 1 / size(), so inverse(forward(x)) gives x. The imaginary parts of the first and the last
    /// bin are ignored. Spans of the wrong size are not used.
    void inverse(std::span<const std::complex<f32>> input, std::span<f32> output) noexcept;

    /// Gives the magnitudes of the forward transform: size() / 2 + 1 values. Spans of the wrong
    /// size are not used.
    void magnitudes(std::span<const f32> input, std::span<f32> output) noexcept;

private:
    struct State;

    /// Makes an FFT from its state. Use create().
    explicit RealFft(std::unique_ptr<State> state) noexcept;

    std::unique_ptr<State> s_;
};

/// Gives a periodic Hann window of a length, for spectral analysis with overlapping frames.
[[nodiscard]] std::vector<f32> hann_window(usize length);

}  // namespace dc::dsp
