// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Time zones: the offset from UTC at a time, and the change between UTC and local time. A local time is the number of
/// seconds since 1970-01-01 00:00 on a clock on the wall in the zone.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>

#include <string>
#include <string_view>

namespace dc {

/// A time zone: UTC, a fixed offset, or an IANA time zone such as "Europe/London".
class TimeZone {
public:
    /// Finds a time zone by name: "UTC", "Z", a fixed offset "+02:00" or "-05:30", or an IANA name.
    /// An IANA name needs the time zone database of the system (has_time_zone_database()).
    /// An unknown name gives ErrorCode::not_found.
    [[nodiscard]] static Result<TimeZone> find(std::string_view name);

    /// Gives UTC.
    [[nodiscard]] static TimeZone utc();

    /// Gives the time zone of this computer. A build with no time zone database gives the present offset, which does
    /// not follow the change of the clocks.
    [[nodiscard]] static TimeZone local();

    /// Gives the name, as find() took it.
    [[nodiscard]] const std::string& name() const noexcept { return name_; }

    /// Gives the offset from UTC, in seconds, at a time in seconds since 1970 (UTC).
    [[nodiscard]] s64 offset_s(s64 utc_s) const;

    /// Gives the local time of a UTC time, in seconds.
    [[nodiscard]] s64 to_local_s(s64 utc_s) const { return utc_s + offset_s(utc_s); }

    /// Gives the UTC time of a local time, in seconds.
    ///
    /// A local time that does not exist, on the day that the clocks go forward, gives the time of the change. A local
    /// time that occurs two times, on the day that the clocks go back, gives the first one.
    [[nodiscard]] s64 to_utc_s(s64 local_s) const;

private:
    /// Keeps the name, a fixed offset, and the zone of the system when there is one.
    TimeZone(std::string name, s64 fixed_offset_s, const void* zone) noexcept;

    std::string name_;
    s64 fixed_offset_s_{0};
    const void* zone_{nullptr};
};

/// Tells if this build has a database of IANA time zones. Without it, TimeZone::find() accepts only UTC and fixed
/// offsets.
[[nodiscard]] bool has_time_zone_database() noexcept;

}  // namespace dc
