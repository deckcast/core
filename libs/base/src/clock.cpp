// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/clock.hpp>

#include <deckcast/base/types.hpp>

#include <chrono>

namespace dc {

/// Gives the time from a monotonic clock, in nanoseconds.
s64 monotonic_ns() noexcept {
    const auto now = std::chrono::steady_clock::now().time_since_epoch();
    return static_cast<s64>(std::chrono::duration_cast<std::chrono::nanoseconds>(now).count());
}

}  // namespace dc
