// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/app/wall_clock.hpp>

#include <deckcast/base/civil.hpp>
#include <deckcast/ui/schedule.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <utility>

namespace dc::app {

namespace {

constexpr s64 minute_ms = 60'000;
constexpr s64 hour_s = 3'600;
constexpr s64 day_s = 86'400;

/// Gives the local time in seconds.
s64 local_of(const TimeZone& zone, s64 time_ms) {
    return zone.to_local_s(civil::floor_div(time_ms, 1000));
}

/// Reads a number of one or two digits, up to a largest value.
std::optional<int> parse_number(std::string_view digits, int largest) {
    if (digits.empty() || digits.size() > 2 ||
        !std::ranges::all_of(digits, [](char c) { return c >= '0' && c <= '9'; })) {
        return std::nullopt;
    }
    int value = 0;
    for (const char c : digits) {
        value = value * 10 + (c - '0');
    }
    return value <= largest ? std::optional(value) : std::nullopt;
}

/// Reads a time of day in seconds after midnight. The hour is necessary. The minutes, the seconds and AM or PM are
/// optional.
std::optional<int> parse_seconds(std::string_view text) {
    std::string t;
    for (const char c : text) {
        if (c != ' ' && c != '.') {
            t += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        }
    }
    const bool pm = t.ends_with("pm");
    const bool am = t.ends_with("am");
    if (pm || am) {
        t.resize(t.size() - 2);
    }
    std::array<int, 3> parts{};
    std::string_view rest = t;
    for (usize i = 0;; ++i) {
        const usize colon = rest.find(':');
        const auto part = i < parts.size() ? parse_number(rest.substr(0, colon), i == 0 ? 23 : 59) : std::nullopt;
        if (!part) {
            return std::nullopt;
        }
        parts[i] = *part;
        if (colon == std::string_view::npos) {
            break;
        }
        rest.remove_prefix(colon + 1);
    }
    int hours = parts[0];
    if (pm || am) {
        if (hours < 1 || hours > 12) {
            return std::nullopt;
        }
        hours = hours % 12 + (pm ? 12 : 0);
    }
    return (hours * 60 + parts[1]) * 60 + parts[2];
}

/// Writes a time of day. The hour has two digits only on a clock with 24 hours.
std::string write_time(s64 second_of_day, bool hours_24, bool with_seconds) {
    const int all = static_cast<int>(second_of_day);
    const int h = all / 3600;
    char text[48];
    int length = std::snprintf(text, sizeof(text), hours_24 ? "%02d:%02d" : "%d:%02d", hours_24 ? h : (h + 11) % 12 + 1,
                               all / 60 % 60);
    std::string out(text, static_cast<usize>(length));
    if (with_seconds) {
        length = std::snprintf(text, sizeof(text), ":%02d", all % 60);
        out.append(text, static_cast<usize>(length));
    }
    if (!hours_24) {
        out += h >= 12 ? " PM" : " AM";
    }
    return out;
}

}  // namespace

/// Keeps the zone.
WallClock::WallClock(TimeZone zone, bool hours_24) : zone_(std::move(zone)), hours_24_(hours_24) {}

/// Leaves out the seconds.
std::string WallClock::time(s64 time_ms) const {
    return write_time(civil::split_seconds(local_of(zone_, time_ms)).second, hours_24_, false);
}

/// Adds the seconds.
std::string WallClock::time_with_seconds(s64 time_ms) const {
    return write_time(civil::split_seconds(local_of(zone_, time_ms)).second, hours_24_, true);
}

/// Uses the names of dc_ui.
std::string WallClock::date(s64 time_ms) const {
    const ui::Date d = ui::Date::from_days(day(time_ms));
    return std::string(ui::weekday_name(d.weekday())) + " " + std::to_string(d.day) + " " + ui::month_name(d.month);
}

/// Uses the local date.
s64 WallClock::day(s64 time_ms) const {
    return civil::split_seconds(local_of(zone_, time_ms)).first;
}

/// Adds the rest of the hour to the UTC time, so that a clock change cannot give an earlier time.
s64 WallClock::next_hour(s64 time_ms) const {
    const s64 seconds = -civil::floor_div(-time_ms, 1000);
    const s64 past = civil::split_seconds(zone_.to_local_s(seconds)).second % hour_s;
    return (seconds + (past == 0 ? 0 : hour_s - past)) * 1000;
}

/// Reads the text and adds it to the date.
std::optional<s64> WallClock::parse(std::string_view text, s64 day) const {
    const auto seconds = parse_seconds(text);
    return seconds ? std::optional(zone_.to_utc_s(day * day_s + *seconds) * 1000) : std::nullopt;
}

/// Tries the date of the start, then the next date.
std::optional<s64> WallClock::parse_after(std::string_view text, s64 start_ms) const {
    const s64 first = day(start_ms);
    const auto today = parse(text, first);
    return !today || *today >= start_ms ? today : parse(text, first + 1);
}

/// Rounds up, so that the text reaches zero only at the end.
std::string duration_text(s64 length_ms) {
    if (length_ms < minute_ms) {
        return "less than 1 min";
    }
    const s64 minutes = (length_ms + minute_ms - 1) / minute_ms;
    const s64 hours = minutes / 60;
    std::string text = hours > 0 ? std::to_string(hours) + " h" : std::string();
    if (minutes % 60 > 0) {
        text += (hours > 0 ? " " : "") + std::to_string(minutes % 60) + " min";
    }
    return text;
}

}  // namespace dc::app
