// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/stems/spectrogram.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <string>
#include <utility>

namespace dc::stems {

namespace {

/// Gives the index of a sample in a signal of a length, with reflection at both ends (the edge
/// sample is not repeated), as torch.nn.functional.pad with mode "reflect" does.
inline std::size_t reflect(std::ptrdiff_t index, std::size_t length) noexcept {
    const auto last = static_cast<std::ptrdiff_t>(length) - 1;
    if (index < 0) {
        index = -index;
    }
    if (index > last) {
        index = 2 * last - index;
    }
    return static_cast<std::size_t>(std::clamp<std::ptrdiff_t>(index, 0, last));
}

/// Copies one windowed frame of a signal into frame. The frame starts at a sample index that can
/// be before the signal start or after its end; such samples come from reflection.
void windowed_frame(std::span<const float> signal, std::ptrdiff_t start, std::span<const float> window,
                    std::span<float> frame) noexcept {
    const std::size_t n = frame.size();
    const auto length = static_cast<std::ptrdiff_t>(signal.size());
    if (start >= 0 && start + static_cast<std::ptrdiff_t>(n) <= length) {
        const float* in = signal.data() + start;
        for (std::size_t i = 0; i < n; ++i) {
            frame[i] = in[i] * window[i];
        }
        return;
    }
    for (std::size_t i = 0; i < n; ++i) {
        frame[i] = signal[reflect(start + static_cast<std::ptrdiff_t>(i), signal.size())] * window[i];
    }
}

}  // namespace

/// Makes the Demucs transform for segments of a length.
Result<DemucsSpectrogram> DemucsSpectrogram::create(std::size_t segment) {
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
DemucsSpectrogram::DemucsSpectrogram(std::size_t segment, dsp::RealFft fft)
    : segment_(segment),
      frames_((segment + hop - 1) / hop),
      fft_(std::move(fft)),
      window_(dsp::hann_window(fft_size)),
      frame_(fft_size),
      spectrum_(fft_size / 2 + 1) {}

/// Transforms planar stereo audio into the Demucs spectrogram.
void DemucsSpectrogram::forward(std::span<const float> planar, std::span<float> spectrogram) noexcept {
    if (planar.size() != 2 * segment_ || spectrogram.size() != spectrogram_size()) {
        return;
    }
    // HTDemucs._spec pads 1536 samples by reflection, then torch.stft pads 2048 more and keeps the
    // frames 2 to 2 + frames(). Thus frame t starts at t × hop - 1536 in the segment.
    const float scale = 1.0F / std::sqrt(static_cast<float>(fft_size));
    const std::size_t t_count = frames_;
    for (std::size_t c = 0; c < 2; ++c) {
        const auto channel = planar.subspan(c * segment_, segment_);
        float* re = spectrogram.data() + (c * 2) * bins * t_count;
        float* im = re + bins * t_count;
        for (std::size_t t = 0; t < t_count; ++t) {
            const auto start = static_cast<std::ptrdiff_t>(t * hop) - static_cast<std::ptrdiff_t>(hop / 2 * 3);
            windowed_frame(channel, start, window_, frame_);
            fft_.forward(frame_, spectrum_);
            for (std::size_t f = 0; f < bins; ++f) {
                re[f * t_count + t] = spectrum_[f].real() * scale;
                im[f * t_count + t] = spectrum_[f].imag() * scale;
            }
        }
    }
}

/// Transforms a Demucs spectrogram into planar stereo audio and adds it to planar.
void DemucsSpectrogram::inverse_add(std::span<const float> spectrogram, std::span<float> planar) noexcept {
    if (planar.size() != 2 * segment_ || spectrogram.size() != spectrogram_size()) {
        return;
    }
    // The inverse of forward(): torch.istft with "normalized" scaling. The sum of the squared
    // windows of 4 frames is 1.5 at each sample of the segment, because the padding frames cover
    // the ends.
    const float scale = std::sqrt(static_cast<float>(fft_size)) / 1.5F;
    const std::size_t t_count = frames_;
    for (std::size_t c = 0; c < 2; ++c) {
        float* out = planar.data() + c * segment_;
        const float* re = spectrogram.data() + (c * 2) * bins * t_count;
        const float* im = re + bins * t_count;
        for (std::size_t t = 0; t < t_count; ++t) {
            for (std::size_t f = 0; f < bins; ++f) {
                spectrum_[f] = {re[f * t_count + t], im[f * t_count + t]};
            }
            spectrum_[bins] = {0.0F, 0.0F};
            fft_.inverse(spectrum_, frame_);
            const auto start = static_cast<std::ptrdiff_t>(t * hop) - static_cast<std::ptrdiff_t>(hop / 2 * 3);
            const std::size_t first = start < 0 ? static_cast<std::size_t>(-start) : 0;
            const auto end = std::min<std::ptrdiff_t>(static_cast<std::ptrdiff_t>(fft_size),
                                                      static_cast<std::ptrdiff_t>(segment_) - start);
            for (auto i = static_cast<std::ptrdiff_t>(first); i < end; ++i) {
                const auto k = static_cast<std::size_t>(i);
                out[static_cast<std::size_t>(start + i)] += frame_[k] * window_[k] * scale;
            }
        }
    }
}

/// Makes the MDX-Net transform.
Result<MdxSpectrogram> MdxSpectrogram::create(std::size_t n_fft, std::size_t hop, std::size_t dim_f,
                                              std::size_t dim_t) {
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
MdxSpectrogram::MdxSpectrogram(std::size_t hop, std::size_t dim_f, std::size_t dim_t, dsp::RealFft fft)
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
    std::vector<double> envelope(chunk_ + n_fft_, 0.0);
    for (std::size_t t = 0; t < dim_t_; ++t) {
        for (std::size_t i = 0; i < n_fft_; ++i) {
            envelope[t * hop_ + i] += static_cast<double>(window_[i]) * window_[i];
        }
    }
    for (std::size_t i = 0; i < chunk_; ++i) {
        const double e = envelope[i + n_fft_ / 2];
        inverse_envelope_[i] = e > 1e-11 ? static_cast<float>(1.0 / e) : 0.0F;
    }
}

/// Transforms planar stereo audio into the MDX-Net spectrogram.
void MdxSpectrogram::forward(std::span<const float> planar, std::span<float> spectrogram) noexcept {
    if (planar.size() != 2 * chunk_ || spectrogram.size() != spectrogram_size()) {
        return;
    }
    for (std::size_t c = 0; c < 2; ++c) {
        const auto channel = planar.subspan(c * chunk_, chunk_);
        float* re = spectrogram.data() + (c * 2) * dim_f_ * dim_t_;
        float* im = re + dim_f_ * dim_t_;
        for (std::size_t t = 0; t < dim_t_; ++t) {
            const auto start = static_cast<std::ptrdiff_t>(t * hop_) - static_cast<std::ptrdiff_t>(n_fft_ / 2);
            windowed_frame(channel, start, window_, frame_);
            fft_.forward(frame_, spectrum_);
            for (std::size_t f = 0; f < dim_f_; ++f) {
                // Ultimate Vocal Remover sets the 3 lowest bins to 0 before the model.
                const bool keep = f >= 3;
                re[f * dim_t_ + t] = keep ? spectrum_[f].real() : 0.0F;
                im[f * dim_t_ + t] = keep ? spectrum_[f].imag() : 0.0F;
            }
        }
    }
}

/// Transforms an MDX-Net spectrogram into planar stereo audio.
void MdxSpectrogram::inverse(std::span<const float> spectrogram, std::span<float> planar) noexcept {
    if (planar.size() != 2 * chunk_ || spectrogram.size() != spectrogram_size()) {
        return;
    }
    for (std::size_t c = 0; c < 2; ++c) {
        const float* re = spectrogram.data() + (c * 2) * dim_f_ * dim_t_;
        const float* im = re + dim_f_ * dim_t_;
        std::fill(sum_.begin(), sum_.end(), 0.0F);
        std::fill(spectrum_.begin(), spectrum_.end(), std::complex<float>{});
        for (std::size_t t = 0; t < dim_t_; ++t) {
            for (std::size_t f = 0; f < dim_f_; ++f) {
                spectrum_[f] = {re[f * dim_t_ + t], im[f * dim_t_ + t]};
            }
            fft_.inverse(spectrum_, frame_);
            float* at = sum_.data() + t * hop_;
            for (std::size_t i = 0; i < n_fft_; ++i) {
                at[i] += frame_[i] * window_[i];
            }
        }
        float* out = planar.data() + c * chunk_;
        for (std::size_t i = 0; i < chunk_; ++i) {
            out[i] = sum_[i + n_fft_ / 2] * inverse_envelope_[i];
        }
    }
}

}  // namespace dc::stems
