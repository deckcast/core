// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Dynamics for mastering: a compressor, a three-band Linkwitz-Riley crossover, a three-band
/// compressor and a look-ahead peak limiter. Processing is real-time safe. The constructors allocate.

#include <deckcast/dsp/biquad.hpp>

#include <array>
#include <cstddef>
#include <span>
#include <vector>

namespace dc::dsp {

/// The settings of a compressor.
struct CompressorSettings {
    double threshold_db{-18.0};  ///< The level where the compression starts, in dBFS.
    double ratio{2.0};         ///< The input change in dB for each 1 dB of output change above the threshold. 1 is off.
    double knee_db{6.0};       ///< The width of the soft knee around the threshold, in dB. 0 is a hard knee.
    double attack_ms{10.0};    ///< The time for the gain reduction to rise by 63 %.
    double release_ms{150.0};  ///< The time for the gain reduction to fall by 63 %.
    double makeup_db{0.0};     ///< The gain after the compression, in dB.
};

/// Gives the static gain change of a compressor for an input level, in dB (0 or less, without makeup).
[[nodiscard]] double compressor_gain_db(const CompressorSettings& settings, double input_db) noexcept;

/// A feed-forward compressor with a peak detector. All channels get the same gain (stereo link), from
/// the loudest channel. It processes up to 8 channels.
class Compressor {
public:
    /// Makes a compressor for a sample rate, with the default settings.
    explicit Compressor(double sample_rate) noexcept;

    /// Sets new settings. The state is kept.
    void set(const CompressorSettings& settings) noexcept;

    /// Gives the settings.
    [[nodiscard]] const CompressorSettings& settings() const noexcept { return settings_; }

    /// Clears the state.
    void reset() noexcept { reduction_db_ = 0.0; }

    /// Compresses interleaved audio in place.
    void process(std::span<float> interleaved, std::size_t channels) noexcept;

    /// Gives the gain reduction at the end of the last block, in dB (0 or more), for a meter.
    [[nodiscard]] double gain_reduction_db() const noexcept { return reduction_db_; }

private:
    double sample_rate_;
    CompressorSettings settings_{};
    double attack_coeff_{0.0};
    double release_coeff_{0.0};
    double makeup_{1.0};
    double reduction_db_{0.0};
};

/// Splits audio into three bands with 4th-order Linkwitz-Riley filters (24 dB/octave). The sum of the
/// bands has a flat magnitude response: the low band also goes through an all-pass at the upper
/// crossover, so that its phase matches the other bands.
class ThreeBandCrossover {
public:
    /// Makes a crossover with the two crossover frequencies (low_hz less than high_hz).
    ThreeBandCrossover(double sample_rate, double low_hz, double high_hz) noexcept;

    /// Sets the crossover frequencies. The state is kept.
    void set_frequencies(double low_hz, double high_hz) noexcept;

    /// Clears the state.
    void reset() noexcept;

    /// Splits interleaved audio into three spans of the same size. The input can be one of the outputs.
    void split(std::span<const float> input, std::span<float> low, std::span<float> mid, std::span<float> high,
               std::size_t channels) noexcept;

private:
    double sample_rate_;
    std::array<Biquad, 2> low_lp_{};     // Low band: low-pass at low_hz.
    std::array<Biquad, 2> low_hp_{};     // The rest: high-pass at low_hz.
    std::array<Biquad, 2> low_ap_lp_{};  // The all-pass at high_hz for the low band: low-pass part.
    std::array<Biquad, 2> low_ap_hp_{};  // The all-pass at high_hz for the low band: high-pass part.
    std::array<Biquad, 2> mid_lp_{};     // Mid band: low-pass at high_hz.
    std::array<Biquad, 2> high_hp_{};    // High band: high-pass at high_hz.
};

/// The settings of a three-band compressor.
struct MultibandSettings {
    double low_hz{120.0};                       ///< The crossover between the low and the mid band.
    double high_hz{2500.0};                     ///< The crossover between the mid and the high band.
    std::array<CompressorSettings, 3> bands{};  ///< The compressor of the low, mid and high band.
};

/// A three-band compressor: a crossover, a compressor in each band, and the sum. With a ratio of 1 in
/// all bands, the output has the same magnitude spectrum as the input.
class MultibandCompressor {
public:
    /// Makes a compressor that processes up to max_channels channels. It allocates its band buffers.
    MultibandCompressor(double sample_rate, std::size_t max_channels = 2, std::size_t block_frames = 512);

    /// Sets new settings. The state is kept.
    void set(const MultibandSettings& settings) noexcept;

    /// Clears the state.
    void reset() noexcept;

    /// Compresses interleaved audio in place, in blocks of block_frames. Channels above max_channels are muted.
    void process(std::span<float> interleaved, std::size_t channels) noexcept;

    /// Gives the gain reduction of a band (0 low, 1 mid, 2 high), in dB.
    [[nodiscard]] double gain_reduction_db(std::size_t band) const noexcept;

private:
    ThreeBandCrossover crossover_;
    std::array<Compressor, 3> compressors_;
    std::size_t max_channels_;
    std::size_t block_frames_;
    std::vector<float> low_;
    std::vector<float> mid_;
    std::vector<float> high_;
};

/// The settings of a limiter.
struct LimiterSettings {
    double ceiling_db{-1.0};    ///< The highest sample peak of the output, in dBFS.
    double release_ms{80.0};    ///< The time for the gain to recover by 63 %.
    double input_gain_db{0.0};  ///< The gain before the limiter, in dB.
};

/// A look-ahead peak limiter: no output sample is above the ceiling. The output is late by latency()
/// frames. All channels get the same gain. It processes up to 8 channels. The limit is for sample
/// peaks; the true peak can be up to about 0.5 dB higher, so keep a margin (for example -1 dBFS).
class Limiter {
public:
    /// Makes a limiter with a look-ahead in milliseconds (at least 1 frame). It allocates its buffers.
    Limiter(double sample_rate, std::size_t channels, double lookahead_ms = 2.0);

    /// Sets new settings. The state is kept.
    void set(const LimiterSettings& settings) noexcept;

    /// Clears the state and the delay line.
    void reset() noexcept;

    /// Limits interleaved audio of the channel count of the constructor, in place.
    void process(std::span<float> interleaved) noexcept;

    /// Gives the delay of the output, in frames.
    [[nodiscard]] std::size_t latency() const noexcept { return window_ - 1; }

    /// Gives the gain reduction of the last frame, in dB (0 or more).
    [[nodiscard]] double gain_reduction_db() const noexcept;

private:
    std::size_t channels_;
    std::size_t window_;  // The look-ahead window, in frames.
    double sample_rate_;
    LimiterSettings settings_{};
    double ceiling_{1.0};
    double input_gain_{1.0};
    double release_coeff_{0.0};
    std::vector<float> delay_;            // The delay line: window_ frames.
    std::vector<double> required_;        // The required gain of the last window_ frames (ring).
    std::vector<std::size_t> min_queue_;  // Indexes of the sliding minimum (monotonic queue, ring).
    std::vector<double> smoothed_;        // The released gain of the last window_ frames (ring), for the average.
    std::size_t head_{0};                 // The ring position of the current frame.
    std::size_t queue_first_{0};          // The first entry of the monotonic queue.
    std::size_t queue_size_{0};           // The entries of the monotonic queue.
    std::size_t frame_{0};                // The frame counter, for the sliding minimum.
    double released_{1.0};
    double sum_{0.0};
    double gain_{1.0};
};

}  // namespace dc::dsp
