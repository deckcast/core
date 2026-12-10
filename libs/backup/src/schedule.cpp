// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/backup/schedule.hpp>

#include "civil.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <optional>
#include <utility>
#include <vector>

#if defined(DC_BACKUP_HAVE_TZDB)
#include <chrono>
#include <stdexcept>
#endif

namespace dc::backup {

namespace {

/// The first and last value of a field, and its names (or none).
struct FieldRange {
    int low;                                               ///< The lowest value.
    int high;                                              ///< The highest value.
    const std::array<std::string_view, 7>* weekday_names;  ///< SUN to SAT for the day of week, or null.
    bool month_names;                                      ///< JAN to DEC are allowed.
    std::string_view label;                                ///< The field name for messages.
};

constexpr std::array<std::string_view, 7> weekday_names = {"SUN", "MON", "TUE", "WED", "THU", "FRI", "SAT"};
constexpr std::array<std::string_view, 12> month_names = {"JAN", "FEB", "MAR", "APR", "MAY", "JUN",
                                                          "JUL", "AUG", "SEP", "OCT", "NOV", "DEC"};

/// Reads one value of a field: a number or a name.
std::optional<int> read_value(std::string_view text, const FieldRange& range) {
    if (text.empty()) {
        return std::nullopt;
    }
    std::string upper;
    for (const char c : text) {
        upper += static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    }
    if (range.weekday_names != nullptr) {
        for (std::size_t i = 0; i < range.weekday_names->size(); ++i) {
            if ((*range.weekday_names)[i] == upper) {
                return static_cast<int>(i);
            }
        }
    }
    if (range.month_names) {
        for (std::size_t i = 0; i < month_names.size(); ++i) {
            if (month_names[i] == upper) {
                return static_cast<int>(i) + 1;
            }
        }
    }
    if (text.size() > 2 || !std::all_of(text.begin(), text.end(), [](char c) { return c >= '0' && c <= '9'; })) {
        return std::nullopt;
    }
    int value = 0;
    for (const char c : text) {
        value = value * 10 + (c - '0');
    }
    if (value < range.low || value > range.high) {
        return std::nullopt;
    }
    return value;
}

/// Reads one field into the bits from range.low to range.high. Gives false when it is not valid.
bool read_field(std::string_view text, const FieldRange& range, std::vector<bool>& bits) {
    bits.assign(static_cast<std::size_t>(range.high) + 1, false);
    std::size_t start = 0;
    while (start <= text.size()) {
        const std::size_t comma = std::min(text.find(',', start), text.size());
        const std::string_view item = text.substr(start, comma - start);
        start = comma + 1;
        std::string_view base = item;
        int step = 1;
        bool stepped = false;
        if (const auto slash = item.find('/'); slash != std::string_view::npos) {
            base = item.substr(0, slash);
            const std::string_view step_text = item.substr(slash + 1);
            if (step_text.empty() || step_text.size() > 2 ||
                !std::all_of(step_text.begin(), step_text.end(), [](char c) { return c >= '0' && c <= '9'; })) {
                return false;
            }
            step = 0;
            for (const char c : step_text) {
                step = step * 10 + (c - '0');
            }
            if (step < 1) {
                return false;
            }
            stepped = true;
        }
        int first = range.low;
        int last = range.high;
        if (base != "*") {
            if (const auto dash = base.find('-'); dash != std::string_view::npos) {
                const auto a = read_value(base.substr(0, dash), range);
                const auto b = read_value(base.substr(dash + 1), range);
                if (!a || !b || *a > *b) {
                    return false;
                }
                first = *a;
                last = *b;
            } else {
                const auto a = read_value(base, range);
                if (!a) {
                    return false;
                }
                first = *a;
                // "a/s" is from a to the end of the field, as in Vixie cron.
                last = stepped ? range.high : *a;
            }
        }
        for (int v = first; v <= last; v += step) {
            bits[static_cast<std::size_t>(v)] = true;
        }
        if (comma == text.size()) {
            break;
        }
    }
    return true;
}

/// Copies the bits of a field into a bitset.
template <std::size_t N>
void copy_bits(const std::vector<bool>& from, std::bitset<N>& to) {
    for (std::size_t i = 0; i < N && i < from.size(); ++i) {
        to[i] = from[i];
    }
}

/// Splits text at runs of spaces and tabs.
std::vector<std::string_view> split_fields(std::string_view text) {
    std::vector<std::string_view> fields;
    std::size_t i = 0;
    while (i < text.size()) {
        while (i < text.size() && (text[i] == ' ' || text[i] == '\t')) {
            ++i;
        }
        const std::size_t start = i;
        while (i < text.size() && text[i] != ' ' && text[i] != '\t') {
            ++i;
        }
        if (i > start) {
            fields.push_back(text.substr(start, i - start));
        }
    }
    return fields;
}

/// Gives the five fields of a macro such as "@daily", or the text.
std::string_view expand_macro(std::string_view text) {
    if (text == "@yearly" || text == "@annually") {
        return "0 0 1 1 *";
    }
    if (text == "@monthly") {
        return "0 0 1 * *";
    }
    if (text == "@weekly") {
        return "0 0 * * 0";
    }
    if (text == "@daily" || text == "@midnight") {
        return "0 0 * * *";
    }
    if (text == "@hourly") {
        return "0 * * * *";
    }
    return text;
}

/// Reads a fixed offset "+hh:mm", "-hh:mm" or "+hh". Gives no value for other text.
std::optional<std::int64_t> fixed_offset(std::string_view text) {
    if (text.size() != 3 && text.size() != 6) {
        return std::nullopt;
    }
    if (text[0] != '+' && text[0] != '-') {
        return std::nullopt;
    }
    const auto digit = [&](std::size_t i) { return text[i] >= '0' && text[i] <= '9'; };
    if (!digit(1) || !digit(2) || (text.size() == 6 && (text[3] != ':' || !digit(4) || !digit(5)))) {
        return std::nullopt;
    }
    const int hours = (text[1] - '0') * 10 + (text[2] - '0');
    const int minutes = text.size() == 6 ? (text[4] - '0') * 10 + (text[5] - '0') : 0;
    if (hours > 14 || minutes > 59) {
        return std::nullopt;
    }
    const std::int64_t seconds = hours * 3600 + minutes * 60;
    return text[0] == '-' ? -seconds : seconds;
}

/// Tells if a day matches the day fields of the schedule.
bool day_matches(const CronSchedule& s, const detail::Civil& date) {
    if (!s.months[static_cast<std::size_t>(date.month)]) {
        return false;
    }
    const bool by_day = s.days[static_cast<std::size_t>(date.day)];
    const bool by_weekday = s.weekdays[static_cast<std::size_t>(date.weekday)];
    if (s.any_day && s.any_weekday) {
        return true;
    }
    if (s.any_day) {
        return by_weekday;
    }
    if (s.any_weekday) {
        return by_day;
    }
    return by_day || by_weekday;
}

/// Gives the UTC time of a local time in seconds. A local time that occurs two times gives the
/// first. A local time in a gap gives the time of the change (the first valid minute after the gap).
std::int64_t to_utc(const TimeZone& zone, std::int64_t local_s) {
    const std::int64_t before = zone.offset_s(local_s - 86400);
    const std::int64_t after = zone.offset_s(local_s + 86400);
    std::optional<std::int64_t> best;
    for (const std::int64_t offset : {before, after}) {
        const std::int64_t t = local_s - offset;
        if (zone.offset_s(t) == offset && (!best || t < *best)) {
            best = t;
        }
    }
    if (best) {
        return *best;
    }
    if (after > before) {
        // A gap: find the first second with the new offset, in (local - after, local - before].
        std::int64_t low = local_s - after;
        std::int64_t high = local_s - before;
        while (low < high) {
            const std::int64_t mid = low + (high - low) / 2;
            if (zone.offset_s(mid) == after) {
                high = mid;
            } else {
                low = mid + 1;
            }
        }
        return low;
    }
    // More than one change in two days: use the offset at the local time read as UTC.
    return local_s - zone.offset_s(local_s);
}

}  // namespace

/// Reads the five fields, or a macro such as "@daily".
Result<CronSchedule> parse_cron(std::string_view text) {
    const auto fields = split_fields(expand_macro(text));
    if (fields.size() != 5) {
        return fail(ErrorCode::invalid_argument,
                    "A cron expression has five fields: minute, hour, day of month, "
                    "month and day of week.");
    }
    const std::array<FieldRange, 5> ranges = {{{0, 59, nullptr, false, "minute"},
                                               {0, 23, nullptr, false, "hour"},
                                               {1, 31, nullptr, false, "day of month"},
                                               {1, 12, nullptr, true, "month"},
                                               {0, 7, &weekday_names, false, "day of week"}}};
    CronSchedule schedule;
    std::vector<bool> bits;
    for (std::size_t i = 0; i < fields.size(); ++i) {
        if (!read_field(fields[i], ranges[i], bits)) {
            return fail(ErrorCode::invalid_argument, "The " + std::string(ranges[i].label) + " field \"" +
                                                         std::string(fields[i]) +
                                                         "\" of the cron expression is not valid.");
        }
        switch (i) {
            case 0: copy_bits(bits, schedule.minutes); break;
            case 1: copy_bits(bits, schedule.hours); break;
            case 2:
                copy_bits(bits, schedule.days);
                schedule.any_day = fields[i] == "*";
                break;
            case 3: copy_bits(bits, schedule.months); break;
            default:
                if (bits[7]) {
                    bits[0] = true;  // 7 is also Sunday.
                }
                copy_bits(bits, schedule.weekdays);
                schedule.any_weekday = fields[i] == "*";
                break;
        }
    }
    return schedule;
}

/// Keeps the parts of a time zone.
TimeZone::TimeZone(std::string name, std::int64_t fixed_offset_s, const void* zone) noexcept
    : name_(std::move(name)), fixed_offset_s_(fixed_offset_s), zone_(zone) {}

/// Gives UTC.
TimeZone TimeZone::utc() {
    return TimeZone("UTC", 0, nullptr);
}

/// Finds a fixed offset, UTC or an IANA time zone.
Result<TimeZone> TimeZone::find(std::string_view name) {
    if (const auto offset = fixed_offset(name)) {
        return TimeZone(std::string(name), *offset, nullptr);
    }
#if defined(DC_BACKUP_HAVE_TZDB)
    try {
        const auto* zone = std::chrono::locate_zone(name);
        return TimeZone(std::string(name), 0, zone);
    } catch (const std::runtime_error&) {
        // Not in the database: UTC names below, or not found.
    }
#endif
    if (name == "UTC" || name == "Z" || name == "Etc/UTC" || name == "GMT" || name == "Etc/GMT") {
        return TimeZone(std::string(name), 0, nullptr);
    }
    return fail(
        ErrorCode::not_found,
        "The time zone \"" + std::string(name) + "\" is not known." +
            (has_time_zone_database() ? std::string()
                                      : std::string(" This build has only UTC and fixed offsets such as +02:00.")));
}

/// Gives the offset of the zone at a UTC time.
std::int64_t TimeZone::offset_s(std::int64_t utc_s) const {
#if defined(DC_BACKUP_HAVE_TZDB)
    if (zone_ != nullptr) {
        const auto* zone = static_cast<const std::chrono::time_zone*>(zone_);
        return zone->get_info(std::chrono::sys_seconds{std::chrono::seconds{utc_s}}).offset.count();
    }
#else
    (void)zone_;  // Always null in a build with no time zone database.
#endif
    (void)utc_s;
    return fixed_offset_s_;
}

/// Tells if the C++ library has the time zone database.
bool has_time_zone_database() noexcept {
#if defined(DC_BACKUP_HAVE_TZDB)
    return true;
#else
    return false;
#endif
}

/// Walks the local days, hours and minutes after the start, and gives the first UTC time after it.
Result<std::int64_t> next_run_ms(const CronSchedule& schedule, const TimeZone& zone, std::int64_t after_ms) {
    const std::int64_t after_s = detail::floor_div(after_ms, 1000);
    const std::int64_t first_minute = detail::floor_div(after_s + zone.offset_s(after_s), 60) + 1;
    const std::int64_t first_day = detail::floor_div(first_minute, 1440);
    constexpr std::int64_t max_days = 8 * 366;
    for (std::int64_t day = first_day; day < first_day + max_days; ++day) {
        const detail::Civil date = detail::civil_of_day(day);
        if (!day_matches(schedule, date)) {
            continue;
        }
        const std::int64_t start = day == first_day ? first_minute - day * 1440 : 0;
        for (std::int64_t minute_of_day = start; minute_of_day < 1440; ++minute_of_day) {
            const auto hour = static_cast<std::size_t>(minute_of_day / 60);
            if (!schedule.hours[hour]) {
                minute_of_day = static_cast<std::int64_t>(hour) * 60 + 59;
                continue;
            }
            if (!schedule.minutes[static_cast<std::size_t>(minute_of_day % 60)]) {
                continue;
            }
            const std::int64_t t = to_utc(zone, (day * 1440 + minute_of_day) * 60);
            if (t > after_s) {
                return t * 1000;
            }
        }
    }
    return fail(ErrorCode::not_found, "The schedule matches no time in the next 8 years.");
}

}  // namespace dc::backup
