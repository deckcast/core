// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The step of the clock of a channel. A radio channel counts milliseconds. A TV channel counts frames.
///
/// All the times of the kit are in milliseconds since 1970 (UTC). Each frame has its own millisecond, so a TV program
/// gets the exact frame back from such a time.

#include <deckcast/base/civil.hpp>
#include <deckcast/base/types.hpp>

namespace dc::broadcast {

/// The number of ticks in one second, as a fraction, for example 30000/1001. Tick 0 is at the start of 1970.
struct TickRate {
    s64 num{1000};  ///< The numerator.
    s64 den{1};     ///< The denominator.

    /// Tells if the rate is usable: at least 1 and at most 1000 ticks in one second.
    [[nodiscard]] constexpr bool valid() const noexcept {
        return den >= 1 && den <= 10'000 && num >= den && num <= 1'000'000 && num <= 1000 * den;
    }

    /// Gives the first tick that is not before a time.
    [[nodiscard]] constexpr s64 to_tick(s64 ms) const noexcept { return -civil::floor_div(-ms * num, 1000 * den); }

    /// Gives the time of a tick. to_tick() of this time gives the same tick.
    [[nodiscard]] constexpr s64 to_ms(s64 tick) const noexcept { return civil::floor_div(tick * 1000 * den, num); }

    /// Gives a length as the nearest number of ticks.
    [[nodiscard]] constexpr s64 ticks(s64 length_ms) const noexcept {
        return civil::floor_div(2 * length_ms * num + 1000 * den, 2000 * den);
    }

    /// Gives the end of an item that starts at a time and has a length. Items in sequence do not drift.
    [[nodiscard]] constexpr s64 end_of(s64 starts_ms, s64 length_ms) const noexcept {
        return to_ms(to_tick(starts_ms) + ticks(length_ms));
    }

    friend bool operator==(const TickRate&, const TickRate&) = default;
};

}  // namespace dc::broadcast
