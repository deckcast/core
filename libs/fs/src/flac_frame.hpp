// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A decoder of FLAC frames (RFC 9639) without a stream header, as a CHD image has them.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>

#include <span>

namespace dc::fs::detail {

/// Decodes FLAC frames of 16-bit stereo sound until out is full. It fails with parse for damaged frames, and with
/// unsupported for another number of channels or bits.
/// @param in The frames, one after the other. Other data can follow.
/// @param out The samples, left and right by turns.
/// @return The bytes that the frames use.
[[nodiscard]] Result<usize> decode_flac_frames(std::span<const u8> in, std::span<s16> out);

}  // namespace dc::fs::detail
