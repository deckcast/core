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

/// An inverse FFT of complex signals of one size, through PFFFT. The rules for threads and sizes are those of RealFft.
class ComplexInverseFft {
public:
    /// Makes an FFT of a size, which can be 16 and each RealFft::valid_size(). It fails with invalid_argument.
    [[nodiscard]] static Result<ComplexInverseFft> create(usize size);

    /// Releases the FFT.
    ~ComplexInverseFft();
    /// Moves an FFT.
    ComplexInverseFft(ComplexInverseFft&& other) noexcept;
    /// Moves an FFT into this one.
    ComplexInverseFft& operator=(ComplexInverseFft&& other) noexcept;

    ComplexInverseFft(const ComplexInverseFft&) = delete;
    ComplexInverseFft& operator=(const ComplexInverseFft&) = delete;

    /// Gives the buffer of size() bins for the next inverse(). The bins after the middle are the negative frequencies.
    [[nodiscard]] std::span<std::complex<f32>> bins() noexcept;

    /// Transforms bins() into size() complex samples. The result is not scaled. The samples stay valid until the next
    /// call.
    [[nodiscard]] std::span<const std::complex<f32>> inverse() noexcept;

private:
    struct State;

    /// Makes an FFT from its state. Use create().
    explicit ComplexInverseFft(std::unique_ptr<State> state) noexcept;

    std::unique_ptr<State> s_;
};

/// Gives a periodic Hann window of a length, for spectral analysis with overlapping frames.
[[nodiscard]] std::vector<f32> hann_window(usize length);

}  // namespace dc::dsp
