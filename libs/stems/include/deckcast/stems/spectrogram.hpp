// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The short-time Fourier transforms of the stem models. Each class gives the same values as the
/// PyTorch code that trained the model, so that the model gets the input that it expects. The
/// spectrograms are in the "complex as channels" layout of the model tensors:
/// [channel × 2 + part][bin][frame], where part 0 is the real part and part 1 the imaginary part.
/// The audio is planar stereo: all samples of the left channel, then all samples of the right.

#include <deckcast/base/result.hpp>
#include <deckcast/dsp/fft.hpp>

#include <complex>
#include <cstddef>
#include <span>
#include <vector>

namespace dc::stems {

/// The STFT of HT-Demucs: FFT size 4096, hop 1024, a Hann window and "normalized" scaling
/// (1 / sqrt(4096)). A segment of L samples gives ceil(L / 1024) frames of 2048 bins. The signal
/// is reflected at both ends, as HTDemucs._spec does. Not real-time safe in create(); forward()
/// and inverse() do not allocate.
class DemucsSpectrogram {
public:
    static constexpr std::size_t fft_size = 4096;  ///< The FFT size.
    static constexpr std::size_t hop = 1024;       ///< The hop size.
    static constexpr std::size_t bins = 2048;      ///< The bins of each frame (the last bin is dropped).

    /// Makes the transform for segments of a length in samples. Fails with invalid_argument for a
    /// segment of 2048 samples or less.
    [[nodiscard]] static Result<DemucsSpectrogram> create(std::size_t segment);

    /// Gives the segment length in samples.
    [[nodiscard]] std::size_t segment() const noexcept { return segment_; }

    /// Gives the frame count of a segment.
    [[nodiscard]] std::size_t frames() const noexcept { return frames_; }

    /// Gives the value count of a spectrogram: 4 × bins × frames().
    [[nodiscard]] std::size_t spectrogram_size() const noexcept { return 4 * bins * frames_; }

    /// Transforms planar stereo audio (2 × segment() samples) into a spectrogram
    /// (spectrogram_size() values). Spans of the wrong size are not used.
    void forward(std::span<const float> planar, std::span<float> spectrogram) noexcept;

    /// Transforms a spectrogram (spectrogram_size() values) into planar stereo audio
    /// (2 × segment() samples) and adds the audio to planar. Spans of the wrong size are not used.
    void inverse_add(std::span<const float> spectrogram, std::span<float> planar) noexcept;

private:
    /// Makes the transform. Use create().
    DemucsSpectrogram(std::size_t segment, dsp::RealFft fft);

    std::size_t segment_;
    std::size_t frames_;
    dsp::RealFft fft_;
    std::vector<float> window_;
    std::vector<float> frame_;
    std::vector<std::complex<float>> spectrum_;
};

/// The STFT of MDX-Net: a Hann window, no scaling, frames centred on multiples of the hop with
/// reflection at both ends (torch.stft with center=True). The model uses only the first dim_f
/// bins; the first 3 bins are set to 0, as Ultimate Vocal Remover does. A chunk has
/// hop × (dim_t - 1) samples and gives dim_t frames. Not real-time safe in create(); forward()
/// and inverse() do not allocate.
class MdxSpectrogram {
public:
    /// Makes the transform. Fails with invalid_argument when the FFT size is not valid for
    /// dsp::RealFft, when dim_f is more than n_fft / 2 + 1, or when the chunk is not longer than
    /// n_fft.
    [[nodiscard]] static Result<MdxSpectrogram> create(std::size_t n_fft, std::size_t hop, std::size_t dim_f,
                                                       std::size_t dim_t);

    /// Gives the chunk length in samples: hop × (dim_t - 1).
    [[nodiscard]] std::size_t chunk() const noexcept { return chunk_; }

    /// Gives the value count of a spectrogram: 4 × dim_f × dim_t.
    [[nodiscard]] std::size_t spectrogram_size() const noexcept { return 4 * dim_f_ * dim_t_; }

    /// Transforms planar stereo audio (2 × chunk() samples) into a spectrogram
    /// (spectrogram_size() values). Spans of the wrong size are not used.
    void forward(std::span<const float> planar, std::span<float> spectrogram) noexcept;

    /// Transforms a spectrogram (spectrogram_size() values) into planar stereo audio
    /// (2 × chunk() samples). The bins above dim_f are 0. Spans of the wrong size are not used.
    void inverse(std::span<const float> spectrogram, std::span<float> planar) noexcept;

private:
    /// Makes the transform. Use create().
    MdxSpectrogram(std::size_t hop, std::size_t dim_f, std::size_t dim_t, dsp::RealFft fft);

    std::size_t n_fft_;
    std::size_t hop_;
    std::size_t dim_f_;
    std::size_t dim_t_;
    std::size_t chunk_;
    dsp::RealFft fft_;
    std::vector<float> window_;
    std::vector<float> inverse_envelope_;  ///< 1 / (sum of window²) for each sample of a chunk.
    std::vector<float> frame_;
    std::vector<float> sum_;
    std::vector<std::complex<float>> spectrum_;
};

}  // namespace dc::stems
