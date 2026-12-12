// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A monotonic clock that is safe to read on the audio thread.

#include <deckcast/base/types.hpp>

#include <cstdint>

namespace dc {

/// Gives the time from a monotonic clock, in nanoseconds.
/// The start point is not defined. Use it only to measure intervals.
[[nodiscard]] s64 monotonic_ns() noexcept;

}  // namespace dc
