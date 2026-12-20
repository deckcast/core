// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Changes between DateTime and a count of seconds since 1970-01-01 00:00. The readers and writers of
/// the file systems add the offset of their own epoch.

#include <deckcast/base/civil.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/volume.hpp>

namespace dc::fs::detail {

/// Gives the date of seconds since 1970-01-01 00:00, with an offset of 0.
[[nodiscard]] constexpr DateTime date_of_seconds(s64 seconds) noexcept {
    const auto [day, rest] = civil::split_seconds(seconds);
    const civil::Civil c = civil::civil_of_day(day);
    DateTime out;
    out.year = static_cast<int>(c.year);
    out.month = c.month;
    out.day = c.day;
    out.hour = static_cast<int>(rest / 3600);
    out.minute = static_cast<int>(rest / 60 % 60);
    out.second = static_cast<int>(rest % 60);
    return out;
}

/// Gives the seconds since 1970-01-01 00:00 of the fields of a date. The offset from UTC is not used.
[[nodiscard]] constexpr s64 seconds_of_date(const DateTime& d) noexcept {
    return civil::day_of_civil(d.year, d.month, d.day) * 86400 + s64{d.hour} * 3600 + s64{d.minute} * 60 + d.second;
}

/// Gives the date of POSIX seconds (since 1970-01-01 00:00), with an offset of 0. 0 gives no date.
[[nodiscard]] constexpr DateTime date_from_unix(s64 seconds) noexcept {
    return seconds == 0 ? DateTime{} : date_of_seconds(seconds);
}

}  // namespace dc::fs::detail
