// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Level meters. All functions are real-time safe.
/// For loudness (LUFS), see loudness.hpp.

#include <deckcast/base/types.hpp>

#include <array>
#include <atomic>
#include <cstddef>
#include <span>

namespace dc::dsp {

/// Gives the largest absolute sample value.
[[nodiscard]] f32 peak(std::span<const f32> samples) noexcept;

/// Gives the root mean square of the samples. An empty span gives 0.
[[nodiscard]] f32 rms(std::span<const f32> samples) noexcept;

/// A peak meter for a VU display, with peak hold and a falling release.
/// The audio thread calls process(). The UI thread calls level() and held_peak():
/// the values are atomic, so no lock is necessary.
class PeakMeter {
public:
    /// The largest channel count that one meter can measure.
    static constexpr usize max_channels = 8;

    /// Makes a meter. hold_ms is how long a peak stays; release_db_per_s is how fast the level falls.
    PeakMeter(f64 sample_rate, f64 hold_ms = 1500.0, f64 release_db_per_s = 20.0) noexcept;

    /// Measures one block of interleaved audio. Audio thread.
    void process(std::span<const f32> interleaved, usize channels) noexcept;

    /// Gives the displayed level of a channel, as a linear gain. Any thread.
    [[nodiscard]] f32 level(usize channel) const noexcept;

    /// Gives the held peak of a channel, as a linear gain. Any thread.
    [[nodiscard]] f32 held_peak(usize channel) const noexcept;

    /// Clears the levels and the held peaks. Audio thread.
    void reset() noexcept;

private:
    f64 sample_rate_;
    f64 hold_frames_;
    f64 release_db_per_s_;
    std::array<f32, max_channels> level_db_{};
    std::array<f32, max_channels> peak_db_{};
    std::array<f64, max_channels> held_for_{};
    std::array<std::atomic<f32>, max_channels> level_out_{};
    std::array<std::atomic<f32>, max_channels> peak_out_{};
};

}  // namespace dc::dsp
