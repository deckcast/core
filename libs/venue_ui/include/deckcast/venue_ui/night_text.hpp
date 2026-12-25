// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The texts of the screens of a night: times on the clock of the venue, and the names of the kinds and the states.

#include <deckcast/base/time_zone.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/venue/night.hpp>

#include <optional>
#include <string>
#include <string_view>

namespace dc::venue_ui {

/// Writes and reads times as the clock of the venue shows them.
class VenueClock {
public:
    /// Makes a clock for a time zone, with 24 hours or with AM and PM.
    explicit VenueClock(TimeZone zone = TimeZone::utc(), bool hours_24 = true);

    /// Gives the time zone.
    [[nodiscard]] const TimeZone& zone() const noexcept { return zone_; }

    /// Gives a time of day, for example "22:50" or "10:50 PM".
    [[nodiscard]] std::string time(s64 time_ms) const;

    /// Gives a date, for example "Fri 25 December".
    [[nodiscard]] std::string date(s64 time_ms) const;

    /// Gives the local date, in days since 1970-01-01.
    [[nodiscard]] s64 day(s64 time_ms) const;

    /// Gives the start of the next full hour on the clock, or the time itself when it is a full hour.
    [[nodiscard]] s64 next_hour(s64 time_ms) const;

    /// Reads a time of day such as "22:50", "9", "10:50 PM" or "10pm", on a local date. A text that is not a time gives
    /// nothing.
    [[nodiscard]] std::optional<s64> parse(std::string_view text, s64 day) const;

    /// Reads a time of day, and gives the first time after a start that has this time on the clock. A night that goes
    /// past midnight needs only the time of day for each of its blocks.
    [[nodiscard]] std::optional<s64> parse_after(std::string_view text, s64 start_ms) const;

private:
    TimeZone zone_;
    bool hours_24_;
};

/// Gives the length of a time, for example "3 h 19 min", "48 min" or "less than 1 min".
[[nodiscard]] std::string duration_text(s64 length_ms);

/// Gives the name of a program for people, for example "Vox". An empty text gives "Any program".
[[nodiscard]] std::string program_name(std::string_view app);

/// Gives the name of a kind of block, for example "DJ set".
[[nodiscard]] const char* name_of(venue::BlockKind kind) noexcept;

/// Gives the name of a kind of moment, for example "Sign-up opens".
[[nodiscard]] const char* name_of(venue::MomentKind kind) noexcept;

/// Gives the name of a state, for example "waiting".
[[nodiscard]] const char* name_of(venue::MomentState state) noexcept;

/// Gives the title of a block, or the name of its kind when it has no title.
[[nodiscard]] std::string title_of(const venue::NightBlock& block);

/// Gives one sentence on the state of the night, for example "On time. Quiz starts in 48 min."
[[nodiscard]] std::string status_text(const venue::NightPlan& plan, s64 now_ms, const VenueClock& clock);

/// Gives one sentence for the first problem of the plan, or an empty text when the plan has none.
[[nodiscard]] std::string problem_text(const venue::NightPlan& plan, const VenueClock& clock);

}  // namespace dc::venue_ui
