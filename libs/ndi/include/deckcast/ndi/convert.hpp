// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Conversions between the sample and pixel layouts of core and the layouts of NDI.

#include <cstdint>
#include <span>
#include <vector>

#include <deckcast/ndi/runtime.hpp>

namespace dc::ndi {

/// Copies interleaved samples (L R L R ...) into one plane for each channel.
/// The planes go one after the other in planar, each with frames samples.
void deinterleave(std::span<const float> interleaved, int channels, std::vector<float>& planar);

/// Copies the planes of an audio frame into interleaved samples (L R L R ...).
void interleave(const AudioFrame& frame, std::vector<float>& interleaved);

/// Converts a video frame into pixels as 0xAARRGGBB values, row by row from the top.
/// This is the layout of dc::ui::SoftwareSurface and dc::ui::Image.
/// Gives false, and leaves argb empty, for a layout that it cannot convert.
bool to_argb(const VideoFrame& frame, std::vector<std::uint32_t>& argb);

/// Gives a frame that sends pixels as 0xAARRGGBB values. On a little-endian CPU the frame uses the
/// pixels directly. On a big-endian CPU it converts them into scratch and uses scratch.
[[nodiscard]] VideoFrame frame_from_argb(std::span<const std::uint32_t> argb, int width, int height,
                                         std::vector<std::uint8_t>& scratch);

}  // namespace dc::ndi
