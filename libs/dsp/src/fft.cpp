// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/dsp/fft.hpp>

#include <pffft.h>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <utility>

namespace dc::dsp {

namespace {

/// Frees memory from pffft_aligned_malloc.
struct AlignedFree {
    /// Frees the memory.
    void operator()(float* p) const noexcept { pffft_aligned_free(p); }
};

/// Memory for floats with the alignment that PFFFT needs for SIMD.
using AlignedFloats = std::unique_ptr<float, AlignedFree>;

/// Allocates aligned memory for a count of floats, or gives null.
AlignedFloats aligned_floats(std::size_t count) {
    return AlignedFloats(static_cast<float*>(pffft_aligned_malloc(count * sizeof(float))));
}

}  // namespace

/// The PFFFT setup and its buffers.
struct RealFft::State {
    PFFFT_Setup* setup{nullptr};
    std::size_t size{0};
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
bool RealFft::valid_size(std::size_t size) noexcept {
    if (size < 32 || size % 32 != 0) {
        return false;
    }
    std::size_t rest = size;
    for (const std::size_t factor : {2U, 3U, 5U}) {
        while (rest % factor == 0) {
            rest /= factor;
        }
    }
    return rest == 1;
}

/// Gives the smallest valid size that is equal to or more than a size.
std::size_t RealFft::next_valid_size(std::size_t size) noexcept {
    std::size_t candidate = size < 32 ? 32 : (size + 31) / 32 * 32;
    while (!valid_size(candidate)) {
        candidate += 32;
    }
    return candidate;
}

/// Makes an FFT of a size.
Result<RealFft> RealFft::create(std::size_t size) {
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
std::size_t RealFft::size() const noexcept {
    return s_->size;
}

/// Transforms real samples into complex bins.
void RealFft::forward(std::span<const float> input, std::span<std::complex<float>> output) noexcept {
    const std::size_t n = s_->size;
    if (input.size() != n || output.size() != n / 2 + 1) {
        return;
    }
    std::copy(input.begin(), input.end(), s_->in.get());
    s_->forward();
    const float* out = s_->out.get();
    output[0] = {out[0], 0.0F};
    output[n / 2] = {out[1], 0.0F};
    for (std::size_t k = 1; k < n / 2; ++k) {
        output[k] = {out[2 * k], out[2 * k + 1]};
    }
}

/// Transforms complex bins into real samples, scaled by 1 / size.
void RealFft::inverse(std::span<const std::complex<float>> input, std::span<float> output) noexcept {
    const std::size_t n = s_->size;
    if (input.size() != n / 2 + 1 || output.size() != n) {
        return;
    }
    float* in = s_->in.get();
    in[0] = input[0].real();
    in[1] = input[n / 2].real();
    for (std::size_t k = 1; k < n / 2; ++k) {
        in[2 * k] = input[k].real();
        in[2 * k + 1] = input[k].imag();
    }
    pffft_transform_ordered(s_->setup, in, s_->out.get(), s_->work.get(), PFFFT_BACKWARD);
    const float scale = 1.0F / static_cast<float>(n);
    const float* out = s_->out.get();
    for (std::size_t i = 0; i < n; ++i) {
        output[i] = out[i] * scale;
    }
}

/// Gives the magnitudes of the forward transform.
void RealFft::magnitudes(std::span<const float> input, std::span<float> output) noexcept {
    const std::size_t n = s_->size;
    if (input.size() != n || output.size() != n / 2 + 1) {
        return;
    }
    std::copy(input.begin(), input.end(), s_->in.get());
    s_->forward();
    const float* out = s_->out.get();
    output[0] = std::fabs(out[0]);
    output[n / 2] = std::fabs(out[1]);
    for (std::size_t k = 1; k < n / 2; ++k) {
        output[k] = std::sqrt(out[2 * k] * out[2 * k] + out[2 * k + 1] * out[2 * k + 1]);
    }
}

/// Gives a periodic Hann window.
std::vector<float> hann_window(std::size_t length) {
    std::vector<float> window(length);
    for (std::size_t i = 0; i < length; ++i) {
        const double phase = 2.0 * std::numbers::pi * static_cast<double>(i) / static_cast<double>(length);
        window[i] = static_cast<float>(0.5 - 0.5 * std::cos(phase));
    }
    return window;
}

}  // namespace dc::dsp
