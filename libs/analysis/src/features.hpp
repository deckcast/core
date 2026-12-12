// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Internal: beat features scaled so that the loud parts of the track are about 1.

#include <deckcast/analysis/structure.hpp>

#include <deckcast/base/types.hpp>

#include <array>
#include <span>
#include <vector>

namespace dc::analysis::detail {

/// The scaled rms, low, mid and high levels of one beat.
using Scaled = std::array<f32, 4>;

/// Gives the features of each beat, divided by the scale levels (rms, low, mid, high).
inline std::vector<Scaled> scale(std::span<const BeatFeature> beats, std::span<const f32> norm) {
    std::vector<Scaled> out;
    out.reserve(beats.size());
    const f32 n0 = norm.size() > 0 ? norm[0] : 1.0F;
    const f32 n1 = norm.size() > 1 ? norm[1] : 1.0F;
    const f32 n2 = norm.size() > 2 ? norm[2] : 1.0F;
    const f32 n3 = norm.size() > 3 ? norm[3] : 1.0F;
    for (const BeatFeature& b : beats) {
        out.push_back({b.rms / n0, b.low / n1, b.mid / n2, b.high / n3});
    }
    return out;
}

/// Gives the distance of two scaled beats: the mean absolute difference of the four levels.
inline f32 distance(const Scaled& a, const Scaled& b) noexcept {
    f32 sum = 0.0F;
    for (usize d = 0; d < 4; ++d) {
        sum += a[d] > b[d] ? a[d] - b[d] : b[d] - a[d];
    }
    return sum / 4.0F;
}

}  // namespace dc::analysis::detail
