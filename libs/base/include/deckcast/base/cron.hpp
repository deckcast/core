// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Cron expressions with five fields, in a time zone, and the time of the next run. dc_backup uses them for its plans.
/// For the repeat rules of a calendar, see repeat_rule.hpp.

#include <deckcast/base/result.hpp>
#include <deckcast/base/time_zone.hpp>
#include <deckcast/base/types.hpp>

#include <bitset>
#include <string_view>

namespace dc {

/// A cron expression with five fields: minute, hour, day of month, month and day of week.
///
/// Each field is "*", a number, a range "a-b", a step "*/s" or "a-b/s", or a list of these with
/// ",". The months can also be JAN to DEC, and the days of the week SUN to SAT (case is ignored).
/// Day 0 and day 7 are Sunday. When both the day of month and the day of week are not "*", a day
/// matches when it matches one of them (as in Vixie cron).
struct CronSchedule {
    std::bitset<60> minutes;  ///< 0 to 59.
    std::bitset<24> hours;    ///< 0 to 23.
    std::bitset<32> days;     ///< 1 to 31. Bit 0 is not used.
    std::bitset<13> months;   ///< 1 to 12. Bit 0 is not used.
    std::bitset<7> weekdays;  ///< 0 (Sunday) to 6 (Saturday).
    bool any_day{true};       ///< The day-of-month field is "*".
    bool any_weekday{true};   ///< The day-of-week field is "*".
};

/// Reads a cron expression. An expression that is not valid gives ErrorCode::invalid_argument with
/// the field in the message.
[[nodiscard]] Result<CronSchedule> parse_cron(std::string_view text);

/// Gives the first time after after_ms (milliseconds since 1970, UTC) that matches the schedule in
/// the time zone, at the start of a minute.
///
/// A local time that does not exist, on the day that the clocks go forward, runs at the first
/// valid minute after the gap. A local time that occurs two times, on the day that the clocks go
/// back, runs one time: at its first occurrence. A schedule that matches no time in the next 8
/// years (for example 30 February) gives ErrorCode::not_found.
[[nodiscard]] Result<s64> next_run_ms(const CronSchedule& schedule, const TimeZone& zone, s64 after_ms);

}  // namespace dc
