// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Short names for the fixed-width number types. Use them in new code in place of the long `std::` names.

#include <cstddef>
#include <cstdint>

namespace dc {

using s8 = std::int8_t;        ///< A signed 8-bit integer.
using s16 = std::int16_t;      ///< A signed 16-bit integer.
using s32 = std::int32_t;      ///< A signed 32-bit integer.
using s64 = std::int64_t;      ///< A signed 64-bit integer.
using u8 = std::uint8_t;       ///< An unsigned 8-bit integer.
using u16 = std::uint16_t;     ///< An unsigned 16-bit integer.
using u32 = std::uint32_t;     ///< An unsigned 32-bit integer.
using u64 = std::uint64_t;     ///< An unsigned 64-bit integer.
using usize = std::size_t;     ///< An unsigned size or index, as wide as a pointer.
using ssize = std::ptrdiff_t;  ///< A signed size or difference, as wide as a pointer.
using f32 = float;             ///< A 32-bit IEEE 754 floating-point number.
using f64 = double;            ///< A 64-bit IEEE 754 floating-point number.

static_assert(sizeof(f32) == 4, "f32 must be 32 bits.");
static_assert(sizeof(f64) == 8, "f64 must be 64 bits.");

}  // namespace dc
