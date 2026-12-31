// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Finds the most probable bits of an EFM signal from one sample for each bit.

#include <deckcast/base/types.hpp>

#include <array>

namespace dc::analog::detail {

/// A Viterbi detector for a signal with 3 or more equal bits in each run. The optics of a disc mix each bit with the
/// bits around it. The detector knows the usual sample for each pattern of 5 bits, and follows slow changes of these
/// samples. It gives the bits in groups, because the search for the best path takes as much time as the other steps.
class BitDetector {
public:
    /// The number of bits in a group.
    static constexpr usize kGroup = 8;
    /// The age of the newest bit of a group, compared with the newest sample. The paths are equal before this age.
    static constexpr usize kDelay = 50;

    /// Starts with the usual samples of a disc.
    BitDetector();

    /// Adds the sample in the middle of a bit. The mean absolute value of the samples can have any size.
    /// @param sample  The sample.
    /// @return  true if bits() has a new group.
    bool push(f32 sample) noexcept;

    /// Gives the last group. The oldest bit is the highest bit.
    [[nodiscard]] u32 bits() const noexcept { return bits_; }

private:
    /// The patterns of 5 bits in which each full run has 3 or more bits.
    static constexpr usize kStates = 12;
    /// The pairs of patterns of which only the better path stays.
    static constexpr usize kPairCount = 4;
    /// The samples that the detector keeps.
    static constexpr usize kRing = 64;

    /// Finds the bits of a group.
    void complete_group() noexcept;

    std::array<f32, kStates> levels_;  // The usual sample of each pattern, for a mean absolute value of 1.
    std::array<f32, kStates + kPairCount> costs_{};  // The error of the best path to each pattern, then of each pair.
    std::array<u64, kStates + kPairCount> paths_{};  // The bits of this path. The newest is the lowest bit.
    std::array<f32, kRing> samples_{};               // The last samples, in a ring.
    usize place_{0};                                 // The first sample of the open group in the ring.
    usize count_{0};                                 // The samples in the open group.
    u32 bits_{0};
    f32 size_{0.0F};  // The mean absolute value of the samples.
};

}  // namespace dc::analog::detail
