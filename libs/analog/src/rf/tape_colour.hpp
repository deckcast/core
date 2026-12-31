// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The colour of a tape. The recorder moves the colour to a carrier of approximately 630 kHz and turns its phase on
/// each line. This stage removes the turns, corrects the phase and the level with the burst, removes the colour of the
/// tracks beside the track, and moves the colour back to its usual frequency.

#include <deckcast/base/types.hpp>

#include <complex>
#include <span>
#include <vector>

#include "field_renderer.hpp"

namespace dc::analog::detail {

/// Makes the colour of the fields of a tape. Each thread has its own object.
class TapeColour {
public:
    /// Makes the stage.
    /// @param standard    The numbers of the format.
    explicit TapeColour(const RfStandard& standard);

    /// Makes the colour of a field.
    /// @param window  The chunks with the field.
    /// @param out     Has the lines. It gets the colour samples, the burst and its steadiness.
    void run(const ChunkWindow& window, RenderedField& out);

private:
    using Phasor = std::complex<f32>;

    /// The size of the burst in all rows.
    struct BurstSize {
        f64 amplitude{0.0};   ///< The size that the recorder made.
        f64 mean{0.0};        ///< The mean of the samples in the middle of the burst.
        f64 same_phase{0.0};  ///< The part that has the same phase on all rows.
    };

    /// Reads the colour signal at the places of the samples of each row, and moves its carrier to 0 Hz.
    void read_rows(const ChunkWindow& window, const RenderedField& out);
    /// Measures the burst of each row.
    void measure_bursts();
    /// Finds how the track turns the phase, and removes the turns from the bursts. It gives the steadiness: 1 is
    /// perfect.
    f64 remove_turns();
    /// Calculates the number that corrects the phase of each row, from the bursts of the rows around it.
    void find_references();
    /// Measures the size of the burst, after the correction of the phase.
    [[nodiscard]] BurstSize measure_size() const;
    /// Mixes each row with its neighbours, and moves it to the colour subcarrier.
    /// @param gain        The factor for the level of the picture.
    /// @param burst_gain  The factor for the level of the burst.
    /// @param out         Gets the samples.
    void write_rows(f64 gain, f64 burst_gain, RenderedField& out) const;

    const RfStandard& standard_;
    const TbcLayout& layout_;
    FieldShape shape_;
    usize rows_{0};                   // The rows of the field.
    std::vector<f32> signal_;         // One part of the colour signal of the field.
    std::vector<f32> real_, imag_;    // The rows, without the carrier.
    std::vector<Phasor> bursts_;      // The burst of each row.
    std::vector<Phasor> turns_;       // The number that removes the turn of each row.
    std::vector<Phasor> references_;  // The number that corrects the phase of each row, with the turn.
};

}  // namespace dc::analog::detail
