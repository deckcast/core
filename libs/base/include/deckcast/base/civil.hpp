// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Calendar dates from day numbers, with no time zone or locale. The algorithms are those of Howard Hinnant
/// (public domain), for the proleptic Gregorian calendar. Day 0 is 1970-01-01.

#include <deckcast/base/types.hpp>

#include <cstdio>
#include <string>
#include <utility>

namespace dc::civil {

/// A date of the proleptic Gregorian calendar.
struct Civil {
    s64 year;     ///< The year, for example 2026.
    int month;    ///< 1 to 12.
    int day;      ///< 1 to 31.
    int weekday;  ///< 0 (Sunday) to 6 (Saturday).
};

/// Divides and rounds down, also for negative numbers.
constexpr s64 floor_div(s64 a, s64 b) noexcept {
    return a / b - ((a % b != 0 && ((a < 0) != (b < 0))) ? 1 : 0);
}

/// Gives the date of a day number (days since 1970-01-01), with the algorithm of Howard Hinnant.
constexpr Civil civil_of_day(s64 days) noexcept {
    const s64 weekday = (days % 7 + 11) % 7;  // 1970-01-01 was a Thursday (4).
    const s64 z = days + 719468;
    const s64 era = floor_div(z, 146097);
    const s64 doe = z - era * 146097;
    const s64 yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const s64 doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const s64 mp = (5 * doy + 2) / 153;
    const s64 day = doy - (153 * mp + 2) / 5 + 1;
    const s64 month = mp < 10 ? mp + 3 : mp - 9;
    return {yoe + era * 400 + (month <= 2 ? 1 : 0), static_cast<int>(month), static_cast<int>(day),
            static_cast<int>(weekday)};
}

/// Gives the day number and the seconds in the day of a time in seconds since 1970-01-01 00:00.
constexpr std::pair<s64, s64> split_seconds(s64 seconds) noexcept {
    const s64 day = floor_div(seconds, 86400);
    return {day, seconds - day * 86400};
}

/// Gives the day number of a date (days since 1970-01-01).
constexpr s64 day_of_civil(s64 year, int month, int day) noexcept {
    const s64 y = year - (month <= 2 ? 1 : 0);
    const s64 era = floor_div(y, 400);
    const s64 yoe = y - era * 400;
    const s64 mp = month > 2 ? month - 3 : month + 9;
    const s64 doy = (153 * mp + 2) / 5 + day - 1;
    const s64 doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

/// Writes the date of a day number as "YYYY-MM-DD".
inline std::string iso_date(s64 days) {
    const Civil c = civil_of_day(days);
    char text[32];
    std::snprintf(text, sizeof(text), "%04lld-%02d-%02d", static_cast<long long>(c.year), c.month, c.day);
    return text;
}

}  // namespace dc::civil
