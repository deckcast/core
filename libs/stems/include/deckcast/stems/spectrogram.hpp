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
#include <deckcast/base/types.hpp>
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
    static constexpr usize fft_size = 4096;  ///< The FFT size.
    static constexpr usize hop = 1024;       ///< The hop size.
    static constexpr usize bins = 2048;      ///< The bins of each frame (the last bin is dropped).

    /// Makes the transform for segments of a length in samples. Fails with invalid_argument for a
    /// segment of 2048 samples or less.
    [[nodiscard]] static Result<DemucsSpectrogram> create(usize segment);

    /// Gives the segment length in samples.
    [[nodiscard]] usize segment() const noexcept { return segment_; }

    /// Gives the frame count of a segment.
    [[nodiscard]] usize frames() const noexcept { return frames_; }

    /// Gives the value count of a spectrogram: 4 × bins × frames().
    [[nodiscard]] usize spectrogram_size() const noexcept { return 4 * bins * frames_; }

    /// Transforms planar stereo audio (2 × segment() samples) into a spectrogram
    /// (spectrogram_size() values). Spans of the wrong size are not used.
    void forward(std::span<const f32> planar, std::span<f32> spectrogram) noexcept;

    /// Transforms a spectrogram (spectrogram_size() values) into planar stereo audio
    /// (2 × segment() samples) and adds the audio to planar. Spans of the wrong size are not used.
    void inverse_add(std::span<const f32> spectrogram, std::span<f32> planar) noexcept;

private:
    /// Makes the transform. Use create().
    DemucsSpectrogram(usize segment, dsp::RealFft fft);

    usize segment_;
    usize frames_;
    dsp::RealFft fft_;
    std::vector<f32> window_;
    std::vector<f32> frame_;
    std::vector<std::complex<f32>> spectrum_;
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
    [[nodiscard]] static Result<MdxSpectrogram> create(usize n_fft, usize hop, usize dim_f, usize dim_t);

    /// Gives the chunk length in samples: hop × (dim_t - 1).
    [[nodiscard]] usize chunk() const noexcept { return chunk_; }

    /// Gives the value count of a spectrogram: 4 × dim_f × dim_t.
    [[nodiscard]] usize spectrogram_size() const noexcept { return 4 * dim_f_ * dim_t_; }

    /// Transforms planar stereo audio (2 × chunk() samples) into a spectrogram
    /// (spectrogram_size() values). Spans of the wrong size are not used.
    void forward(std::span<const f32> planar, std::span<f32> spectrogram) noexcept;

    /// Transforms a spectrogram (spectrogram_size() values) into planar stereo audio
    /// (2 × chunk() samples). The bins above dim_f are 0. Spans of the wrong size are not used.
    void inverse(std::span<const f32> spectrogram, std::span<f32> planar) noexcept;

private:
    /// Makes the transform. Use create().
    MdxSpectrogram(usize hop, usize dim_f, usize dim_t, dsp::RealFft fft);

    usize n_fft_;
    usize hop_;
    usize dim_f_;
    usize dim_t_;
    usize chunk_;
    dsp::RealFft fft_;
    std::vector<f32> window_;
    std::vector<f32> inverse_envelope_;  ///< 1 / (sum of window²) for each sample of a chunk.
    std::vector<f32> frame_;
    std::vector<f32> sum_;
    std::vector<std::complex<f32>> spectrum_;
};

}  // namespace dc::stems
