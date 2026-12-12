// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Waveform data for track displays: the level of the audio in short time steps ("bins"), with
/// the peak of three frequency bands for a coloured display. Also a compact binary form to keep
/// the data in the library database.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/dsp/biquad.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace dc::analysis {

/// The settings of a WaveformBuilder.
struct WaveformOptions {
    f64 bins_per_second{100.0};     ///< Time resolution. 100 gives one bin for each 10 ms.
    f64 low_crossover_hz{250.0};    ///< The upper limit of the low band.
    f64 high_crossover_hz{2500.0};  ///< The lower limit of the high band.
};

/// The level of the audio in one time step. All channels are mixed to mono first.
struct WaveformBin {
    f32 min{0.0F};   ///< The lowest sample value (-1.0 to 0.0 for audio in full scale).
    f32 max{0.0F};   ///< The highest sample value (0.0 to 1.0 for audio in full scale).
    f32 rms{0.0F};   ///< The root mean square level.
    f32 low{0.0F};   ///< The peak of the low band (below low_crossover_hz).
    f32 mid{0.0F};   ///< The peak of the mid band.
    f32 high{0.0F};  ///< The peak of the high band (above high_crossover_hz).
};

/// The waveform data of a track.
struct Waveform {
    f64 sample_rate{0.0};           ///< The sample rate of the audio.
    f64 frames_per_bin{0.0};        ///< The frame count of each bin. The last bin can have fewer.
    u64 frames{0};                  ///< The frame count of all audio.
    std::vector<WaveformBin> bins;  ///< The bins, in time order.

    /// Gives the length of the audio in seconds.
    [[nodiscard]] f64 duration_s() const noexcept {
        return sample_rate > 0.0 ? static_cast<f64>(frames) / sample_rate : 0.0;
    }
};

/// Makes waveform data from audio that comes in blocks. Not real-time safe: the bin list grows.
class WaveformBuilder {
public:
    /// Makes a builder for interleaved audio with a channel count.
    WaveformBuilder(f64 sample_rate, usize channels, const WaveformOptions& options = {});

    /// Reserves memory for audio of a known length, so that add() does not reallocate.
    void reserve(u64 total_frames);

    /// Adds interleaved audio. A partial frame at the end is ignored.
    void add(std::span<const f32> interleaved);

    /// Gives the waveform data, with the last partial bin, and starts again.
    [[nodiscard]] Waveform finish();

private:
    /// Adds the current bin to the list and clears it.
    void close_bin();

    f64 sample_rate_;
    usize channels_;
    usize frames_per_bin_;
    std::array<dsp::Biquad, 2> low_{};
    std::array<dsp::Biquad, 4> mid_{};
    std::array<dsp::Biquad, 2> high_{};
    std::vector<f32> mono_;
    std::vector<f32> low_buf_;
    std::vector<f32> mid_buf_;
    std::vector<f32> high_buf_;
    std::vector<WaveformBin> bins_;
    WaveformBin current_{};
    f64 sum_squares_{0.0};
    usize in_bin_{0};
    u64 frames_{0};
};

/// Gives a waveform with fewer bins, for example one bin for each pixel of an overview display.
/// Each new bin covers a group of old bins: min and max are the extremes, rms is the RMS of the
/// group, and the bands are the largest peaks. With bins of 0, or more bins than the input has,
/// it gives a copy of the input.
[[nodiscard]] Waveform overview(const Waveform& waveform, usize bins);

/// Encodes waveform data in the compact DeckCast waveform format, version 1: 6 bytes for each
/// bin. See docs/modules/analysis.md for the layout.
[[nodiscard]] std::vector<u8> encode_waveform(const Waveform& waveform);

/// Decodes data in the DeckCast waveform format. It fails with parse for data that is not
/// complete or not in the format.
[[nodiscard]] Result<Waveform> decode_waveform(std::span<const u8> data);

}  // namespace dc::analysis
