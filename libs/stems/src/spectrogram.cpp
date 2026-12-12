// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/stems/spectrogram.hpp>

#include <deckcast/base/types.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <string>
#include <utility>

namespace dc::stems {

namespace {

/// Gives the index of a sample in a signal of a length, with reflection at both ends (the edge
/// sample is not repeated), as torch.nn.functional.pad with mode "reflect" does.
inline usize reflect(ssize index, usize length) noexcept {
    const auto last = static_cast<ssize>(length) - 1;
    if (index < 0) {
        index = -index;
    }
    if (index > last) {
        index = 2 * last - index;
    }
    return static_cast<usize>(std::clamp<ssize>(index, 0, last));
}

/// Copies one windowed frame of a signal into frame. The frame starts at a sample index that can
/// be before the signal start or after its end; such samples come from reflection.
void windowed_frame(std::span<const f32> signal, ssize start, std::span<const f32> window,
                    std::span<f32> frame) noexcept {
    const usize n = frame.size();
    const auto length = static_cast<ssize>(signal.size());
    if (start >= 0 && start + static_cast<ssize>(n) <= length) {
        const f32* in = signal.data() + start;
        for (usize i = 0; i < n; ++i) {
            frame[i] = in[i] * window[i];
        }
        return;
    }
    for (usize i = 0; i < n; ++i) {
        frame[i] = signal[reflect(start + static_cast<ssize>(i), signal.size())] * window[i];
    }
}

}  // namespace

/// Makes the Demucs transform for segments of a length.
Result<DemucsSpectrogram> DemucsSpectrogram::create(usize segment) {
    if (segment <= fft_size) {
        return fail(ErrorCode::invalid_argument, "The Demucs segment must be longer than 4096 samples");
    }
    auto fft = dsp::RealFft::create(fft_size);
    if (!fft) {
        return fft.error();
    }
    return DemucsSpectrogram(segment, std::move(fft).value());
}

/// Makes the Demucs transform.
DemucsSpectrogram::DemucsSpectrogram(usize segment, dsp::RealFft fft)
    : segment_(segment),
      frames_((segment + hop - 1) / hop),
      fft_(std::move(fft)),
      window_(dsp::hann_window(fft_size)),
      frame_(fft_size),
      spectrum_(fft_size / 2 + 1) {}

/// Transforms planar stereo audio into the Demucs spectrogram.
void DemucsSpectrogram::forward(std::span<const f32> planar, std::span<f32> spectrogram) noexcept {
    if (planar.size() != 2 * segment_ || spectrogram.size() != spectrogram_size()) {
        return;
    }
    // HTDemucs._spec pads 1536 samples by reflection, then torch.stft pads 2048 more and keeps the
    // frames 2 to 2 + frames(). Thus frame t starts at t × hop - 1536 in the segment.
    const f32 scale = 1.0F / std::sqrt(static_cast<f32>(fft_size));
    const usize t_count = frames_;
    for (usize c = 0; c < 2; ++c) {
        const auto channel = planar.subspan(c * segment_, segment_);
        f32* re = spectrogram.data() + (c * 2) * bins * t_count;
        f32* im = re + bins * t_count;
        for (usize t = 0; t < t_count; ++t) {
            const auto start = static_cast<ssize>(t * hop) - static_cast<ssize>(hop / 2 * 3);
            windowed_frame(channel, start, window_, frame_);
            fft_.forward(frame_, spectrum_);
            for (usize f = 0; f < bins; ++f) {
                re[f * t_count + t] = spectrum_[f].real() * scale;
                im[f * t_count + t] = spectrum_[f].imag() * scale;
            }
        }
    }
}

/// Transforms a Demucs spectrogram into planar stereo audio and adds it to planar.
void DemucsSpectrogram::inverse_add(std::span<const f32> spectrogram, std::span<f32> planar) noexcept {
    if (planar.size() != 2 * segment_ || spectrogram.size() != spectrogram_size()) {
        return;
    }
    // The inverse of forward(): torch.istft with "normalized" scaling. The sum of the squared
    // windows of 4 frames is 1.5 at each sample of the segment, because the padding frames cover
    // the ends.
    const f32 scale = std::sqrt(static_cast<f32>(fft_size)) / 1.5F;
    const usize t_count = frames_;
    for (usize c = 0; c < 2; ++c) {
        f32* out = planar.data() + c * segment_;
        const f32* re = spectrogram.data() + (c * 2) * bins * t_count;
        const f32* im = re + bins * t_count;
        for (usize t = 0; t < t_count; ++t) {
            for (usize f = 0; f < bins; ++f) {
                spectrum_[f] = {re[f * t_count + t], im[f * t_count + t]};
            }
            spectrum_[bins] = {0.0F, 0.0F};
            fft_.inverse(spectrum_, frame_);
            const auto start = static_cast<ssize>(t * hop) - static_cast<ssize>(hop / 2 * 3);
            const usize first = start < 0 ? static_cast<usize>(-start) : 0;
            const auto end = std::min<ssize>(static_cast<ssize>(fft_size), static_cast<ssize>(segment_) - start);
            for (auto i = static_cast<ssize>(first); i < end; ++i) {
                const auto k = static_cast<usize>(i);
                out[static_cast<usize>(start + i)] += frame_[k] * window_[k] * scale;
            }
        }
    }
}

/// Makes the MDX-Net transform.
Result<MdxSpectrogram> MdxSpectrogram::create(usize n_fft, usize hop, usize dim_f, usize dim_t) {
    if (!dsp::RealFft::valid_size(n_fft)) {
        return fail(ErrorCode::invalid_argument, "The MDX-Net FFT size " + std::to_string(n_fft) + " is not supported");
    }
    if (dim_f == 0 || dim_f > n_fft / 2 + 1 || hop == 0 || dim_t < 2 || hop * (dim_t - 1) <= n_fft) {
        return fail(ErrorCode::invalid_argument, "The MDX-Net spectrogram settings are not valid");
    }
    auto fft = dsp::RealFft::create(n_fft);
    if (!fft) {
        return fft.error();
    }
    return MdxSpectrogram(hop, dim_f, dim_t, std::move(fft).value());
}

/// Makes the MDX-Net transform and calculates the window envelope of the inverse.
MdxSpectrogram::MdxSpectrogram(usize hop, usize dim_f, usize dim_t, dsp::RealFft fft)
    : n_fft_(fft.size()),
      hop_(hop),
      dim_f_(dim_f),
      dim_t_(dim_t),
      chunk_(hop * (dim_t - 1)),
      fft_(std::move(fft)),
      window_(dsp::hann_window(n_fft_)),
      inverse_envelope_(chunk_),
      frame_(n_fft_),
      sum_(chunk_ + n_fft_),
      spectrum_(n_fft_ / 2 + 1) {
    // torch.istft divides by the sum of the squared windows at each sample.
    std::vector<f64> envelope(chunk_ + n_fft_, 0.0);
    for (usize t = 0; t < dim_t_; ++t) {
        for (usize i = 0; i < n_fft_; ++i) {
            envelope[t * hop_ + i] += static_cast<f64>(window_[i]) * window_[i];
        }
    }
    for (usize i = 0; i < chunk_; ++i) {
        const f64 e = envelope[i + n_fft_ / 2];
        inverse_envelope_[i] = e > 1e-11 ? static_cast<f32>(1.0 / e) : 0.0F;
    }
}

/// Transforms planar stereo audio into the MDX-Net spectrogram.
void MdxSpectrogram::forward(std::span<const f32> planar, std::span<f32> spectrogram) noexcept {
    if (planar.size() != 2 * chunk_ || spectrogram.size() != spectrogram_size()) {
        return;
    }
    for (usize c = 0; c < 2; ++c) {
        const auto channel = planar.subspan(c * chunk_, chunk_);
        f32* re = spectrogram.data() + (c * 2) * dim_f_ * dim_t_;
        f32* im = re + dim_f_ * dim_t_;
        for (usize t = 0; t < dim_t_; ++t) {
            const auto start = static_cast<ssize>(t * hop_) - static_cast<ssize>(n_fft_ / 2);
            windowed_frame(channel, start, window_, frame_);
            fft_.forward(frame_, spectrum_);
            for (usize f = 0; f < dim_f_; ++f) {
                // Ultimate Vocal Remover sets the 3 lowest bins to 0 before the model.
                const bool keep = f >= 3;
                re[f * dim_t_ + t] = keep ? spectrum_[f].real() : 0.0F;
                im[f * dim_t_ + t] = keep ? spectrum_[f].imag() : 0.0F;
            }
        }
    }
}

/// Transforms an MDX-Net spectrogram into planar stereo audio.
void MdxSpectrogram::inverse(std::span<const f32> spectrogram, std::span<f32> planar) noexcept {
    if (planar.size() != 2 * chunk_ || spectrogram.size() != spectrogram_size()) {
        return;
    }
    for (usize c = 0; c < 2; ++c) {
        const f32* re = spectrogram.data() + (c * 2) * dim_f_ * dim_t_;
        const f32* im = re + dim_f_ * dim_t_;
        std::fill(sum_.begin(), sum_.end(), 0.0F);
        std::fill(spectrum_.begin(), spectrum_.end(), std::complex<f32>{});
        for (usize t = 0; t < dim_t_; ++t) {
            for (usize f = 0; f < dim_f_; ++f) {
                spectrum_[f] = {re[f * dim_t_ + t], im[f * dim_t_ + t]};
            }
            fft_.inverse(spectrum_, frame_);
            f32* at = sum_.data() + t * hop_;
            for (usize i = 0; i < n_fft_; ++i) {
                at[i] += frame_[i] * window_[i];
            }
        }
        f32* out = planar.data() + c * chunk_;
        for (usize i = 0; i < chunk_; ++i) {
            out[i] = sum_[i + n_fft_ / 2] * inverse_envelope_[i];
        }
    }
}

}  // namespace dc::stems
