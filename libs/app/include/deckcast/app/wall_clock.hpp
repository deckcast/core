// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Times as people read and type them: the time of day and the date in a time zone, and the length of a time.

#include <deckcast/base/time_zone.hpp>
#include <deckcast/base/types.hpp>

#include <optional>
#include <string>
#include <string_view>

namespace dc::app {

/// Writes and reads times as a clock on the wall shows them, in one time zone.
class WallClock {
public:
    /// Makes a clock for a time zone, with 24 hours or with AM and PM.
    explicit WallClock(TimeZone zone = TimeZone::utc(), bool hours_24 = true);

    /// Gives the time zone.
    [[nodiscard]] const TimeZone& zone() const noexcept { return zone_; }

    /// Gives a time of day, for example "22:50" or "10:50 PM".
    [[nodiscard]] std::string time(s64 time_ms) const;

    /// Gives a time of day with the seconds, for example "22:50:07" or "10:50:07 PM".
    [[nodiscard]] std::string time_with_seconds(s64 time_ms) const;

    /// Gives a date, for example "Fri 25 December".
    [[nodiscard]] std::string date(s64 time_ms) const;

    /// Gives the local date, in days since 1970-01-01.
    [[nodiscard]] s64 day(s64 time_ms) const;

    /// Gives the start of the next full hour on the clock, or the time itself when it is a full hour.
    [[nodiscard]] s64 next_hour(s64 time_ms) const;

    /// Reads a time of day such as "22:50", "9", "22:50:07", "10:50 PM" or "10pm", on a local date. A text that is not
    /// a time gives nothing.
    [[nodiscard]] std::optional<s64> parse(std::string_view text, s64 day) const;

    /// Reads a time of day, and gives the first time after a start that has this time on the clock. A plan that goes
    /// past midnight needs only the time of day for each of its parts.
    [[nodiscard]] std::optional<s64> parse_after(std::string_view text, s64 start_ms) const;

private:
    TimeZone zone_;
    bool hours_24_;
};

/// Gives the length of a time, for example "3 h 19 min", "48 min" or "less than 1 min".
[[nodiscard]] std::string duration_text(s64 length_ms);

}  // namespace dc::app
