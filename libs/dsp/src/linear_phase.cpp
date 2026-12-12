// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/dsp/linear_phase.hpp>

#include <deckcast/base/types.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <utility>

namespace dc::dsp {

namespace {

/// The block size of the offline filter.
constexpr usize offline_block = 8192;

}  // namespace

/// Designs the filter by frequency sampling: a zero-phase response, an inverse FFT and a Blackman window.
Result<std::vector<f32>> design_linear_phase_fir(const GainFunction& gain, f64 sample_rate, usize taps) {
    if (taps < 3 || taps % 2 == 0) {
        return fail(ErrorCode::invalid_argument, "A linear-phase filter needs an odd number of taps, 3 or more");
    }
    if (!(sample_rate > 0.0) || !gain) {
        return fail(ErrorCode::invalid_argument, "A linear-phase filter needs a sample rate and a gain function");
    }
    // Sample the gain on a grid four times finer than the filter, so the window does the smoothing.
    const usize size = RealFft::next_valid_size(std::max<usize>(taps * 4, 1024));
    auto fft = RealFft::create(size);
    if (!fft.ok()) {
        return fft.error();
    }
    std::vector<std::complex<f32>> spectrum(size / 2 + 1);
    for (usize k = 0; k < spectrum.size(); ++k) {
        const f64 value = gain(static_cast<f64>(k) * sample_rate / static_cast<f64>(size));
        spectrum[k] = {std::isfinite(value) ? static_cast<f32>(value) : 0.0F, 0.0F};
    }
    std::vector<f32> impulse(size);
    fft.value().inverse(spectrum, impulse);

    // The zero-phase response is centred on sample 0. Move its centre to the middle of the filter.
    const usize centre = (taps - 1) / 2;
    const f64 span = static_cast<f64>(taps - 1);
    std::vector<f32> out(taps);
    for (usize i = 0; i < taps; ++i) {
        const usize source = (i + size - centre) % size;
        const f64 x = 2.0 * std::numbers::pi * static_cast<f64>(i) / span;
        const f64 window = 0.42 - 0.5 * std::cos(x) + 0.08 * std::cos(2.0 * x);
        out[i] = static_cast<f32>(static_cast<f64>(impulse[source]) * window);
    }
    // Make the filter exactly symmetric, against rounding in the FFT.
    for (usize i = 0; i < centre; ++i) {
        const f32 mean = 0.5F * (out[i] + out[taps - 1 - i]);
        out[i] = mean;
        out[taps - 1 - i] = mean;
    }
    return out;
}

/// Gives about eight periods of the lowest frequency as taps, odd, from 1025 to 65537.
usize linear_phase_taps_for(f64 sample_rate, f64 lowest_freq_hz) noexcept {
    const f64 lowest = std::max(lowest_freq_hz, 10.0);
    const f64 wanted = std::clamp(8.0 * sample_rate / lowest, 1025.0, 65537.0);
    auto taps = static_cast<usize>(std::ceil(wanted));
    if (taps % 2 == 0) {
        ++taps;
    }
    return std::min<usize>(taps, 65537);
}

/// Makes the FFT of the filter for a block size.
Result<FirConvolver> FirConvolver::create(std::span<const f32> taps, usize block_size) {
    if (taps.empty() || block_size == 0) {
        return fail(ErrorCode::invalid_argument, "A convolver needs a filter and a block size");
    }
    const usize size = RealFft::next_valid_size(block_size + taps.size() - 1);
    auto fft = RealFft::create(size);
    if (!fft.ok()) {
        return fft.error();
    }
    std::vector<f32> padded(size, 0.0F);
    std::copy(taps.begin(), taps.end(), padded.begin());
    std::vector<std::complex<f32>> response(size / 2 + 1);
    fft.value().forward(padded, response);
    return FirConvolver(std::move(fft).value(), std::move(response), block_size);
}

/// Stores the parts and allocates the work buffers.
FirConvolver::FirConvolver(RealFft fft, std::vector<std::complex<f32>> response, usize block)
    : fft_(std::move(fft)),
      response_(std::move(response)),
      spectrum_(response_.size()),
      frame_(fft_.size()),
      tail_(fft_.size() - block),
      block_(block) {}

/// Convolves one block: FFT, multiply by the filter, inverse FFT, then adds the tail of the earlier blocks.
void FirConvolver::process(std::span<f32> block) noexcept {
    if (block.size() != block_) {
        return;
    }
    std::copy(block.begin(), block.end(), frame_.begin());
    std::fill(frame_.begin() + static_cast<ssize>(block_), frame_.end(), 0.0F);
    fft_.forward(frame_, spectrum_);
    for (usize k = 0; k < spectrum_.size(); ++k) {
        spectrum_[k] *= response_[k];
    }
    fft_.inverse(spectrum_, frame_);

    const usize tail_size = tail_.size();
    for (usize i = 0; i < block_; ++i) {
        block[i] = frame_[i] + (i < tail_size ? tail_[i] : 0.0F);
    }
    // Move the tail forward by one block, then add the new part.
    for (usize j = 0; j < tail_size; ++j) {
        const usize from = j + block_;
        tail_[j] = (from < tail_size ? tail_[from] : 0.0F) + frame_[block_ + j];
    }
}

/// Clears the tail.
void FirConvolver::reset() noexcept {
    std::fill(tail_.begin(), tail_.end(), 0.0F);
}

/// Filters each channel with the convolver and drops the first (taps - 1) / 2 output samples.
Result<void> filter_linear_phase(std::span<f32> interleaved, usize channels, std::span<const f32> taps) {
    if (channels == 0 || taps.empty() || taps.size() % 2 == 0) {
        return fail(ErrorCode::invalid_argument, "Give channels and a filter with an odd number of taps");
    }
    const usize frames = interleaved.size() / channels;
    if (frames == 0) {
        return {};
    }
    const usize delay = (taps.size() - 1) / 2;
    const usize block = std::min(offline_block, frames + delay);
    auto convolver = FirConvolver::create(taps, block);
    if (!convolver.ok()) {
        return convolver.error();
    }
    FirConvolver& fir = convolver.value();
    const usize blocks = (frames + delay + block - 1) / block;
    std::vector<f32> buffer(block);
    for (usize ch = 0; ch < channels; ++ch) {
        fir.reset();
        for (usize b = 0; b < blocks; ++b) {
            const usize start = b * block;
            for (usize i = 0; i < block; ++i) {
                const usize frame = start + i;
                buffer[i] = frame < frames ? interleaved[frame * channels + ch] : 0.0F;
            }
            fir.process(buffer);
            // Output sample n belongs to input frame n - delay.
            for (usize i = 0; i < block; ++i) {
                const usize n = start + i;
                if (n >= delay && n - delay < frames) {
                    interleaved[(n - delay) * channels + ch] = buffer[i];
                }
            }
        }
    }
    return {};
}

}  // namespace dc::dsp
