// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/time_zone.hpp>

#include <deckcast/base/civil.hpp>

#include "system_zone.hpp"

#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <optional>
#include <utility>

namespace dc {

namespace {

/// The seconds of one day.
constexpr s64 day_s = 86'400;

/// Reads a fixed offset "+hh:mm", "-hh:mm" or "+hh". Gives no value for other text.
std::optional<s64> fixed_offset(std::string_view text) {
    if (text.size() != 3 && text.size() != 6) {
        return std::nullopt;
    }
    if (text[0] != '+' && text[0] != '-') {
        return std::nullopt;
    }
    const auto digit = [&](usize i) { return text[i] >= '0' && text[i] <= '9'; };
    if (!digit(1) || !digit(2) || (text.size() == 6 && (text[3] != ':' || !digit(4) || !digit(5)))) {
        return std::nullopt;
    }
    const int hours = (text[1] - '0') * 10 + (text[2] - '0');
    const int minutes = text.size() == 6 ? (text[4] - '0') * 10 + (text[5] - '0') : 0;
    if (hours > 14 || minutes > 59) {
        return std::nullopt;
    }
    const s64 seconds = hours * 3600 + minutes * 60;
    return text[0] == '-' ? -seconds : seconds;
}

/// Gives the present offset of this computer, in seconds. All the zones have full minutes now.
s64 present_offset_s() {
    const std::time_t now = std::time(nullptr);
    std::tm local{};
#if defined(_WIN32)
    if (localtime_s(&local, &now) != 0) {
        return 0;
    }
#else
    if (localtime_r(&now, &local) == nullptr) {
        return 0;
    }
#endif
    const s64 clock = civil::day_of_civil(local.tm_year + 1900LL, local.tm_mon + 1, local.tm_mday) * day_s +
                      local.tm_hour * 3600LL + local.tm_min * 60LL + local.tm_sec;
    return clock - static_cast<s64>(now);
}

/// Writes an offset in the form that find() reads, for example "-05:30".
std::string offset_name(s64 offset_s) {
    const auto minutes = static_cast<int>(std::abs(offset_s) / 60);
    char text[16];
    std::snprintf(text, sizeof text, "%c%02d:%02d", offset_s < 0 ? '-' : '+', minutes / 60, minutes % 60);
    return text;
}

}  // namespace

/// Keeps the parts of a time zone.
TimeZone::TimeZone(std::string name, s64 fixed_offset_s, const void* zone) noexcept
    : name_(std::move(name)), fixed_offset_s_(fixed_offset_s), zone_(zone) {}

/// Gives UTC.
TimeZone TimeZone::utc() {
    return TimeZone("UTC", 0, nullptr);
}

/// A setting of the system that is not in the database also gives the offset.
TimeZone TimeZone::local() {
    if (auto zone = find(detail::local_zone_name())) {
        return std::move(zone).value();
    }
    const s64 offset = present_offset_s();
    return TimeZone(offset_name(offset), offset, nullptr);
}

/// Finds a fixed offset, UTC or an IANA time zone. The UTC names work without a database.
Result<TimeZone> TimeZone::find(std::string_view name) {
    if (const auto offset = fixed_offset(name)) {
        return TimeZone(std::string(name), *offset, nullptr);
    }
    if (name == "UTC" || name == "Z" || name == "Etc/UTC" || name == "GMT" || name == "Etc/GMT") {
        return TimeZone(std::string(name), 0, nullptr);
    }
    if (const void* zone = detail::find_system_zone(name)) {
        return TimeZone(std::string(name), 0, zone);
    }
    return fail(
        ErrorCode::not_found,
        "The time zone \"" + std::string(name) + "\" is not known." +
            (has_time_zone_database() ? std::string()
                                      : std::string(" This build has only UTC and fixed offsets such as +02:00.")));
}

/// Asks the system when the zone is from its database.
s64 TimeZone::offset_s(s64 utc_s) const {
    return zone_ != nullptr ? detail::system_zone_offset_s(zone_, utc_s) : fixed_offset_s_;
}

/// Tries the offsets of one day before and one day after the time.
s64 TimeZone::to_utc_s(s64 local_s) const {
    if (zone_ == nullptr) {
        return local_s - fixed_offset_s_;
    }
    const s64 before = offset_s(local_s - day_s);
    const s64 after = offset_s(local_s + day_s);
    if (before == after && offset_s(local_s - before) == before) {
        return local_s - before;
    }
    std::optional<s64> best;
    for (const s64 offset : {before, after}) {
        const s64 t = local_s - offset;
        if (offset_s(t) == offset && (!best || t < *best)) {
            best = t;
        }
    }
    if (best) {
        return *best;
    }
    if (after > before) {
        // A gap: find the first second with the new offset, in (local - after, local - before].
        s64 low = local_s - after;
        s64 high = local_s - before;
        while (low < high) {
            const s64 mid = low + (high - low) / 2;
            if (offset_s(mid) == after) {
                high = mid;
            } else {
                low = mid + 1;
            }
        }
        return low;
    }
    // More than one change in two days: use the offset at the local time read as UTC.
    return local_s - offset_s(local_s);
}

/// Tells which file of src/platform is in the build.
bool has_time_zone_database() noexcept {
    return detail::system_has_zones;
}

}  // namespace dc
