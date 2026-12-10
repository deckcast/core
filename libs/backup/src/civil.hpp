// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Calendar dates from day numbers, with no time zone or locale. Internal to dc_backup.

#include <cstdint>

namespace dc::backup::detail {

/// A date of the proleptic Gregorian calendar.
struct Civil {
    std::int64_t year;  ///< The year, for example 2026.
    int month;          ///< 1 to 12.
    int day;            ///< 1 to 31.
    int weekday;        ///< 0 (Sunday) to 6 (Saturday).
};

/// Divides and rounds down, also for negative numbers.
constexpr std::int64_t floor_div(std::int64_t a, std::int64_t b) noexcept {
    return a / b - ((a % b != 0 && ((a < 0) != (b < 0))) ? 1 : 0);
}

/// Gives the date of a day number (days since 1970-01-01), with the algorithm of Howard Hinnant.
constexpr Civil civil_of_day(std::int64_t days) noexcept {
    const std::int64_t weekday = (days % 7 + 11) % 7;  // 1970-01-01 was a Thursday (4).
    const std::int64_t z = days + 719468;
    const std::int64_t era = floor_div(z, 146097);
    const std::int64_t doe = z - era * 146097;
    const std::int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const std::int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const std::int64_t mp = (5 * doy + 2) / 153;
    const std::int64_t day = doy - (153 * mp + 2) / 5 + 1;
    const std::int64_t month = mp < 10 ? mp + 3 : mp - 9;
    return {yoe + era * 400 + (month <= 2 ? 1 : 0), static_cast<int>(month), static_cast<int>(day),
            static_cast<int>(weekday)};
}

/// Gives the day number of a date (days since 1970-01-01).
constexpr std::int64_t day_of_civil(std::int64_t year, int month, int day) noexcept {
    const std::int64_t y = year - (month <= 2 ? 1 : 0);
    const std::int64_t era = floor_div(y, 400);
    const std::int64_t yoe = y - era * 400;
    const std::int64_t mp = month > 2 ? month - 3 : month + 9;
    const std::int64_t doy = (153 * mp + 2) / 5 + day - 1;
    const std::int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

}  // namespace dc::backup::detail
