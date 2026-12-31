// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/dsp/fft.hpp>

#include <deckcast/base/types.hpp>

#include <pffft/pffft.h>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <utility>

namespace dc::dsp {

namespace {

/// Frees memory from pffft_aligned_malloc.
struct AlignedFree {
    /// Frees the memory.
    void operator()(f32* p) const noexcept { pffft_aligned_free(p); }
};

/// Memory for floats with the alignment that PFFFT needs for SIMD.
using AlignedFloats = std::unique_ptr<f32, AlignedFree>;

/// Allocates aligned memory for a count of floats, or gives null.
AlignedFloats aligned_floats(usize count) {
    return AlignedFloats(static_cast<f32*>(pffft_aligned_malloc(count * sizeof(f32))));
}

}  // namespace

/// The PFFFT setup and its buffers.
struct RealFft::State {
    PFFFT_Setup* setup{nullptr};
    usize size{0};
    AlignedFloats in;
    AlignedFloats out;
    AlignedFloats work;

    /// Releases the setup.
    ~State() {
        if (setup != nullptr) {
            pffft_destroy_setup(setup);
        }
    }

    /// Transforms the input buffer into the output buffer, in the order
    /// [re 0, re N/2, re 1, im 1, re 2, im 2, ...].
    void forward() noexcept { pffft_transform_ordered(setup, in.get(), out.get(), work.get(), PFFFT_FORWARD); }
};

/// Tells if PFFFT supports a size.
bool RealFft::valid_size(usize size) noexcept {
    if (size < 32 || size % 32 != 0) {
        return false;
    }
    usize rest = size;
    for (const usize factor : {2U, 3U, 5U}) {
        while (rest % factor == 0) {
            rest /= factor;
        }
    }
    return rest == 1;
}

/// Gives the smallest valid size that is equal to or more than a size.
usize RealFft::next_valid_size(usize size) noexcept {
    usize candidate = size < 32 ? 32 : (size + 31) / 32 * 32;
    while (!valid_size(candidate)) {
        candidate += 32;
    }
    return candidate;
}

/// Makes an FFT of a size.
Result<RealFft> RealFft::create(usize size) {
    if (!valid_size(size) || size > (1U << 24)) {
        return fail(ErrorCode::invalid_argument,
                    "The FFT size must be a multiple of 32 with only the prime factors 2, 3 and 5.");
    }
    auto state = std::make_unique<State>();
    state->size = size;
    state->setup = pffft_new_setup(static_cast<int>(size), PFFFT_REAL);
    state->in = aligned_floats(size);
    state->out = aligned_floats(size);
    state->work = aligned_floats(size);
    if (state->setup == nullptr || !state->in || !state->out || !state->work) {
        return fail(ErrorCode::internal, "PFFFT could not make the FFT.");
    }
    return RealFft(std::move(state));
}

/// Makes an FFT from its state.
RealFft::RealFft(std::unique_ptr<State> state) noexcept : s_(std::move(state)) {}

/// Releases the FFT.
RealFft::~RealFft() = default;

/// Moves an FFT.
RealFft::RealFft(RealFft&& other) noexcept = default;

/// Moves an FFT into this one.
RealFft& RealFft::operator=(RealFft&& other) noexcept = default;

/// Gives the size.
usize RealFft::size() const noexcept {
    return s_->size;
}

/// Transforms real samples into complex bins.
void RealFft::forward(std::span<const f32> input, std::span<std::complex<f32>> output) noexcept {
    const usize n = s_->size;
    if (input.size() != n || output.size() != n / 2 + 1) {
        return;
    }
    std::copy(input.begin(), input.end(), s_->in.get());
    s_->forward();
    const f32* out = s_->out.get();
    output[0] = {out[0], 0.0F};
    output[n / 2] = {out[1], 0.0F};
    for (usize k = 1; k < n / 2; ++k) {
        output[k] = {out[2 * k], out[2 * k + 1]};
    }
}

/// Transforms complex bins into real samples, scaled by 1 / size.
void RealFft::inverse(std::span<const std::complex<f32>> input, std::span<f32> output) noexcept {
    const usize n = s_->size;
    if (input.size() != n / 2 + 1 || output.size() != n) {
        return;
    }
    f32* in = s_->in.get();
    in[0] = input[0].real();
    in[1] = input[n / 2].real();
    for (usize k = 1; k < n / 2; ++k) {
        in[2 * k] = input[k].real();
        in[2 * k + 1] = input[k].imag();
    }
    pffft_transform_ordered(s_->setup, in, s_->out.get(), s_->work.get(), PFFFT_BACKWARD);
    const f32 scale = 1.0F / static_cast<f32>(n);
    const f32* out = s_->out.get();
    for (usize i = 0; i < n; ++i) {
        output[i] = out[i] * scale;
    }
}

/// Gives the magnitudes of the forward transform.
void RealFft::magnitudes(std::span<const f32> input, std::span<f32> output) noexcept {
    const usize n = s_->size;
    if (input.size() != n || output.size() != n / 2 + 1) {
        return;
    }
    std::copy(input.begin(), input.end(), s_->in.get());
    s_->forward();
    const f32* out = s_->out.get();
    output[0] = std::fabs(out[0]);
    output[n / 2] = std::fabs(out[1]);
    for (usize k = 1; k < n / 2; ++k) {
        output[k] = std::sqrt(out[2 * k] * out[2 * k] + out[2 * k + 1] * out[2 * k + 1]);
    }
}

/// The PFFFT setup and the buffers of a complex FFT.
struct ComplexInverseFft::State {
    PFFFT_Setup* setup{nullptr};
    usize size{0};
    AlignedFloats in;
    AlignedFloats out;
    AlignedFloats work;

    /// Releases the setup.
    ~State() {
        if (setup != nullptr) {
            pffft_destroy_setup(setup);
        }
    }
};

/// Makes a complex FFT of a size.
Result<ComplexInverseFft> ComplexInverseFft::create(usize size) {
    if ((size != 16 && !RealFft::valid_size(size)) || size > (1U << 23)) {
        return fail(ErrorCode::invalid_argument, "PFFFT does not support this FFT size.");
    }
    auto state = std::make_unique<State>();
    state->size = size;
    state->setup = pffft_new_setup(static_cast<int>(size), PFFFT_COMPLEX);
    state->in = aligned_floats(2 * size);
    state->out = aligned_floats(2 * size);
    state->work = aligned_floats(2 * size);
    if (state->setup == nullptr || !state->in || !state->out || !state->work) {
        return fail(ErrorCode::internal, "PFFFT could not make the FFT.");
    }
    std::fill_n(state->in.get(), 2 * size, 0.0F);
    return ComplexInverseFft(std::move(state));
}

/// Makes an FFT from its state.
ComplexInverseFft::ComplexInverseFft(std::unique_ptr<State> state) noexcept : s_(std::move(state)) {}

/// Releases the FFT.
ComplexInverseFft::~ComplexInverseFft() = default;

/// Moves an FFT.
ComplexInverseFft::ComplexInverseFft(ComplexInverseFft&& other) noexcept = default;

/// Moves an FFT into this one.
ComplexInverseFft& ComplexInverseFft::operator=(ComplexInverseFft&& other) noexcept = default;

/// Gives the input buffer. The layout of std::complex is two floats, so the cast is correct.
std::span<std::complex<f32>> ComplexInverseFft::bins() noexcept {
    return {reinterpret_cast<std::complex<f32>*>(s_->in.get()), s_->size};
}

/// Transforms the input buffer into the output buffer.
std::span<const std::complex<f32>> ComplexInverseFft::inverse() noexcept {
    pffft_transform_ordered(s_->setup, s_->in.get(), s_->out.get(), s_->work.get(), PFFFT_BACKWARD);
    return {reinterpret_cast<const std::complex<f32>*>(s_->out.get()), s_->size};
}

/// Gives a periodic Hann window.
std::vector<f32> hann_window(usize length) {
    std::vector<f32> window(length);
    for (usize i = 0; i < length; ++i) {
        const f64 phase = 2.0 * std::numbers::pi * static_cast<f64>(i) / static_cast<f64>(length);
        window[i] = static_cast<f32>(0.5 - 0.5 * std::cos(phase));
    }
    return window;
}

}  // namespace dc::dsp
