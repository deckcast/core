// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Level meters. All functions are real-time safe.
/// Loudness (LUFS) comes later through libebur128.

#include <array>
#include <atomic>
#include <cstddef>
#include <span>

namespace dc::dsp {

/// Gives the largest absolute sample value.
[[nodiscard]] float peak(std::span<const float> samples) noexcept;

/// Gives the root mean square of the samples. An empty span gives 0.
[[nodiscard]] float rms(std::span<const float> samples) noexcept;

/// A peak meter for a VU display, with peak hold and a falling release.
/// The audio thread calls process(). The UI thread calls level() and held_peak():
/// the values are atomic, so no lock is necessary.
class PeakMeter {
public:
    /// The largest channel count that one meter can measure.
    static constexpr std::size_t max_channels = 8;

    /// Makes a meter. hold_ms is how long a peak stays; release_db_per_s is how fast the level falls.
    PeakMeter(double sample_rate, double hold_ms = 1500.0, double release_db_per_s = 20.0) noexcept;

    /// Measures one block of interleaved audio. Audio thread.
    void process(std::span<const float> interleaved, std::size_t channels) noexcept;

    /// Gives the displayed level of a channel, as a linear gain. Any thread.
    [[nodiscard]] float level(std::size_t channel) const noexcept;

    /// Gives the held peak of a channel, as a linear gain. Any thread.
    [[nodiscard]] float held_peak(std::size_t channel) const noexcept;

    /// Clears the levels and the held peaks. Audio thread.
    void reset() noexcept;

private:
    double sample_rate_;
    double hold_frames_;
    double release_db_per_s_;
    std::array<float, max_channels> level_db_{};
    std::array<float, max_channels> peak_db_{};
    std::array<double, max_channels> held_for_{};
    std::array<std::atomic<float>, max_channels> level_out_{};
    std::array<std::atomic<float>, max_channels> peak_out_{};
};

}  // namespace dc::dsp
