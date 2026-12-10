// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Backup schedules (asset storage spec, section 17.5): cron expressions with five fields, in a time
/// zone, and the time of the next run.

#include <deckcast/base/result.hpp>

#include <bitset>
#include <cstdint>
#include <string>
#include <string_view>

namespace dc::backup {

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

/// A time zone: UTC, a fixed offset, or an IANA time zone such as "Europe/London".
class TimeZone {
public:
    /// Finds a time zone by name: "UTC", "Z", a fixed offset "+02:00" or "-05:30", or an IANA name.
    /// An IANA name needs the time zone database of the C++ library (has_time_zone_database()).
    /// An unknown name gives ErrorCode::not_found.
    [[nodiscard]] static Result<TimeZone> find(std::string_view name);

    /// Gives UTC.
    [[nodiscard]] static TimeZone utc();

    /// Gives the name, as find() took it.
    [[nodiscard]] const std::string& name() const noexcept { return name_; }

    /// Gives the offset from UTC, in seconds, at a time in seconds since 1970 (UTC).
    [[nodiscard]] std::int64_t offset_s(std::int64_t utc_s) const;

private:
    /// Keeps the name, a fixed offset, and the IANA zone when there is one.
    TimeZone(std::string name, std::int64_t fixed_offset_s, const void* zone) noexcept;

    std::string name_;
    std::int64_t fixed_offset_s_{0};
    const void* zone_{nullptr};
};

/// Tells if this build has the IANA time zone database. Without it, TimeZone::find() accepts only
/// UTC and fixed offsets.
[[nodiscard]] bool has_time_zone_database() noexcept;

/// Gives the first time after after_ms (milliseconds since 1970, UTC) that matches the schedule in
/// the time zone, at the start of a minute.
///
/// A local time that does not exist, on the day that the clocks go forward, runs at the first
/// valid minute after the gap. A local time that occurs two times, on the day that the clocks go
/// back, runs one time: at its first occurrence. A schedule that matches no time in the next 8
/// years (for example 30 February) gives ErrorCode::not_found.
[[nodiscard]] Result<std::int64_t> next_run_ms(const CronSchedule& schedule, const TimeZone& zone,
                                               std::int64_t after_ms);

}  // namespace dc::backup
