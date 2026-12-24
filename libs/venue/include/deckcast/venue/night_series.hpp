// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Nights that repeat, for example each Friday. A series has a model night, a time zone and a repeat rule. The nights
/// of the series keep the times on the clock of the venue, also when the clocks change. The types do not read a clock
/// or a database.

#include <deckcast/base/repeat_rule.hpp>
#include <deckcast/base/result.hpp>
#include <deckcast/base/time_zone.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/venue/night.hpp>

#include <optional>
#include <string>
#include <vector>

namespace dc::venue {

/// The ID of a series. 0 is no series.
using SeriesId = s64;

/// A series of nights.
struct NightSeries {
    SeriesId id{0};    ///< The ID.
    Night model;       ///< The night that each new night copies. Its start is also the start of the series.
    std::string zone;  ///< The time zone of the venue, for example "Europe/London". Refer to TimeZone::find().
    std::string rule;  ///< The repeat rule, for example "FREQ=WEEKLY;BYDAY=FR". Refer to parse_repeat_rule().
};

/// A night of a series that is not made yet.
struct PlannedNight {
    SeriesId series{0};  ///< The series.
    s64 day{0};          ///< The local date of the start, in days since 1970-01-01. A series has one night on a day.
    Night night;         ///< The title, the venue and the times. The ID is 0.
};

/// Calculates the nights of one series.
class NightCalendar {
public:
    /// Reads the time zone and the rule of a series. Gives the errors of TimeZone::find() and parse_repeat_rule().
    [[nodiscard]] static Result<NightCalendar> of(NightSeries series);

    /// Gives the series.
    [[nodiscard]] const NightSeries& series() const noexcept { return series_; }

    /// Gives the local date of a time, in days since 1970-01-01.
    [[nodiscard]] s64 day_of(s64 time_ms) const;

    /// Gives the night on a local date, or nothing when the series has no night on that date.
    [[nodiscard]] std::optional<PlannedNight> on(s64 day) const;

    /// Gives the nights that have a part between two times, in the order of their start.
    [[nodiscard]] std::vector<PlannedNight> between(s64 from_ms, s64 to_ms) const;

    /// Copies the plan of the model night to a local date. The moments wait again, and the handovers are not copied.
    /// It leaves out a block that is empty because its hour does not exist on the day that the clocks go forward.
    [[nodiscard]] NightPlan copy_to(s64 day, const NightPlan& model) const;

private:
    /// Keeps the parts.
    NightCalendar(NightSeries series, TimeZone zone, RepeatRule rule);

    /// Moves a time of the model night to the same time on the clock, for the night on a local date.
    [[nodiscard]] s64 move(s64 time_ms, s64 day) const;

    /// Copies the times of the model night to a local date. Does not check the rule.
    [[nodiscard]] PlannedNight copy_night(s64 day) const;

    NightSeries series_;
    TimeZone zone_;
    RepeatRule rule_;
};

}  // namespace dc::venue
