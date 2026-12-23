// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Makes the MPEG program stream of a still for a segment item. An encoder gives each picture as an elementary stream
/// with one I-picture (see encode_disc_still() in dc_media). The usual multiplexers put video into stream E0 only, but
/// a still of a Video CD must be in stream E1 (normal resolution) or E2 (high resolution).

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/vcd/disc.hpp>

#include <span>
#include <vector>

namespace dc::vcd {

/// The largest elementary stream of a still of normal resolution: the video buffer of a Video CD player.
inline constexpr usize kStillBytes = usize{40} * 1024;
/// The largest elementary stream of a still of high resolution.
inline constexpr usize kHighStillBytes = usize{224} * 1024;

/// The size of a still in pixels.
struct StillSize {
    u32 width{0};   ///< The width.
    u32 height{0};  ///< The height.
    /// Compares both fields.
    friend bool operator==(const StillSize&, const StillSize&) = default;
};

/// Gives the size of a still for a disc: 352×240, 352×288, 480×480 or 480×576, or 704×480 or 704×576 for high
/// resolution.
[[nodiscard]] StillSize still_size(DiscKind kind, VideoSystem system, bool high) noexcept;

/// Makes the program stream of a still. normal is the picture of normal resolution. high is the same picture in high
/// resolution, or empty. An item of high resolution has both, so that a player without high resolution can show it.
[[nodiscard]] Result<std::vector<u8>> make_still_stream(DiscKind kind, std::span<const u8> normal,
                                                        std::span<const u8> high = {});

}  // namespace dc::vcd
