// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The repeat rules of a calendar: the RRULE of RFC 5545 (iCalendar), for example "each Monday to Friday" or "the last
/// Sunday of each month". The rules work on local time, so that an event stays at the same time on the clock when the
/// clocks change.

#include <deckcast/base/result.hpp>
#include <deckcast/base/time_zone.hpp>
#include <deckcast/base/types.hpp>

#include <bitset>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace dc {

/// The period of a repeat rule.
enum class Frequency : u8 {
    daily,    ///< FREQ=DAILY
    weekly,   ///< FREQ=WEEKLY
    monthly,  ///< FREQ=MONTHLY
    yearly,   ///< FREQ=YEARLY
};

/// One day of BYDAY, for example "MO", "2TU" (the second Tuesday) or "-1SU" (the last Sunday).
struct RuleWeekday {
    int weekday{0};  ///< 0 (Sunday) to 6 (Saturday), as in civil::Civil.
    int ordinal{0};  ///< The number of the day in the month or the year. Negative counts from the end. 0 is each one.
};

/// A repeat rule. The default repeats each day without an end.
struct RepeatRule {
    Frequency frequency{Frequency::daily};  ///< FREQ
    int interval{1};                        ///< INTERVAL: 2 is each second period. 1 or more.
    std::optional<int> count;               ///< COUNT: the number of events. Not together with until_s.
    std::optional<s64> until_s;             ///< UNTIL: the last time that is permitted, in seconds since 1970.
    bool until_utc{false};                  ///< until_s is UTC. When false, it is local time.
    std::bitset<13> months;                 ///< BYMONTH: 1 to 12. No bit is each month. Bit 0 is not used.
    std::vector<int> month_days;            ///< BYMONTHDAY: 1 to 31, or -1 (the last day) to -31.
    std::vector<RuleWeekday> weekdays;      ///< BYDAY
    std::vector<int> positions;             ///< BYSETPOS: the numbers of the events to keep in each period.
    int week_start{1};                      ///< WKST: 0 (Sunday) to 6. The default is Monday.
};

/// Reads an RRULE, for example "FREQ=WEEKLY;BYDAY=MO,WE;UNTIL=20271231T235959Z". The text "RRULE:" before it is
/// permitted. A rule that is not valid gives ErrorCode::invalid_argument. The parts that core does not have (hours,
/// minutes, seconds, BYWEEKNO and BYYEARDAY) give ErrorCode::unsupported.
[[nodiscard]] Result<RepeatRule> parse_repeat_rule(std::string_view text);

/// Gives the RRULE text of a rule, without "RRULE:".
[[nodiscard]] std::string to_text(const RepeatRule& rule);

/// Gives the rule "each month on the same weekday" for a day in days since 1970, for example the second Tuesday. A day
/// in the fifth week gives the last such weekday, because not each month has five.
[[nodiscard]] RepeatRule monthly_weekday_rule(s64 day);

/// Gives the local start times of the events of a rule in [from_s, to_s), in order. All times are local, in seconds
/// since 1970. first_s is the start of the series (DTSTART): it gives the time of day, and the days that the rule does
/// not tell. No event is before it. An event at first_s occurs only when it agrees with the rule. The zone is for an
/// UNTIL in UTC.
///
/// A month that does not have the day has no event: "each month on the 31st" has seven events in a year.
[[nodiscard]] std::vector<s64> repeat_times(const RepeatRule& rule, s64 first_s, const TimeZone& zone, s64 from_s,
                                            s64 to_s);

}  // namespace dc
