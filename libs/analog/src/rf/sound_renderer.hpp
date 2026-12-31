// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Makes the two analogue sound channels of a LaserDisc at 44.1 kHz. The sample clock follows the lines of the video,
/// so the sound stays with the picture and the speed errors of the player go away.

#include <deckcast/base/types.hpp>

#include <array>
#include <span>
#include <vector>

#include "field_renderer.hpp"

namespace dc::analog::detail {

/// Changes the sound signal of the chunks to samples. One thread uses it, in the order of the capture.
class SoundRenderer {
public:
    /// Makes a renderer.
    /// @param standard    The numbers of the system.
    /// @param video_rate  The samples of the video in a second.
    SoundRenderer(const DiscStandard& standard, f64 video_rate);

    /// Adds the sound of the next chunk.
    void push(const RfChunk& chunk);

    /// Adds the samples of the next field to a list, left and right.
    /// @param lines  The starts of the lines of the field, in video samples.
    /// @param rows   The lines of the field.
    /// @param out    Gets the samples. The samples that are there stay.
    /// It gives the number of sample frames.
    u32 run(std::span<const f64> lines, u32 rows, std::vector<s16>& out);

private:
    /// Gives the part by which the lines around a row are too long.
    [[nodiscard]] f64 speed_error(std::span<const f64> lines, usize row) const noexcept;

    /// Removes the samples that are not necessary any more.
    void drop_before(f64 place);

    f64 samples_per_line_;
    f64 usual_line_;              // The length of a line at the correct speed, in video samples.
    std::array<f32, 2> carrier_;  // The carriers, in units of the full deviation.
    f64 rate_;                    // The samples of the sound signal in a second.
    std::vector<f32> filter_;     // kPlaces groups of taps_ factors.
    usize taps_{0};
    f32 smooth_{0.0F};  // The factor of the de-emphasis.
    f32 drift_{0.0F};   // The factor of the filter that removes a constant error.
    std::array<std::vector<f32>, 2> signal_;
    std::array<f32, 2> last_{};    // The last good deviation.
    std::array<f32, 2> level_{};   // The state of the de-emphasis.
    std::array<f32, 2> centre_{};  // The constant error of the carrier.
    s64 origin_{0};                // The place of signal_[0] in the capture.
    u64 line_count_{0};            // The lines before the next field.
    u64 sample_count_{0};          // The samples before the next field.
};

}  // namespace dc::analog::detail
