// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/repeat_rule.hpp>

#include <deckcast/base/civil.hpp>
#include <deckcast/base/text.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <cstdio>

namespace dc {

namespace {

constexpr s64 day_s = 86'400;

/// The limits of INTERVAL and COUNT. They stop a rule that never ends its search.
constexpr int max_interval = 9'999;
constexpr int max_count = 100'000;

constexpr std::array<std::string_view, 7> day_names = {"SU", "MO", "TU", "WE", "TH", "FR", "SA"};
constexpr std::array<std::string_view, 4> frequency_names = {"DAILY", "WEEKLY", "MONTHLY", "YEARLY"};

/// Reads a whole number in [low, high], with an optional sign.
std::optional<int> read_number(std::string_view text, int low, int high) {
    if (text.starts_with('+')) {
        text.remove_prefix(1);
        if (text.starts_with('-')) {
            return std::nullopt;
        }
    }
    int value = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (error != std::errc{} || end != text.data() + text.size() || value < low || value > high) {
        return std::nullopt;
    }
    return value;
}

/// Calls read(item) for each item of a list with ",". Gives false when an item is not valid.
template <class Read>
bool read_list(std::string_view text, const Read& read) {
    for (;;) {
        const usize comma = text.find(',');
        if (!read(text.substr(0, comma))) {
            return false;
        }
        if (comma == std::string_view::npos) {
            return true;
        }
        text.remove_prefix(comma + 1);
    }
}

/// Reads the name of a weekday, for example "MO".
std::optional<int> read_weekday(std::string_view text) {
    const auto found = std::find(day_names.begin(), day_names.end(), text);
    return found == day_names.end() ? std::nullopt : std::optional<int>(static_cast<int>(found - day_names.begin()));
}

/// Reads one item of BYDAY.
bool read_rule_weekday(std::string_view item, std::vector<RuleWeekday>& out) {
    if (item.size() < 2) {
        return false;
    }
    const auto weekday = read_weekday(item.substr(item.size() - 2));
    const std::string_view number = item.substr(0, item.size() - 2);
    const auto ordinal = number.empty() ? std::optional<int>(0) : read_number(number, -53, 53);
    if (!weekday || !ordinal || (!number.empty() && *ordinal == 0)) {
        return false;
    }
    out.push_back({*weekday, *ordinal});
    return true;
}

/// Reads a list of numbers from -limit to limit, without 0.
bool read_signed_list(std::string_view text, int limit, std::vector<int>& out) {
    return read_list(text, [&](std::string_view item) {
        const auto n = read_number(item, -limit, limit);
        if (n && *n != 0) {
            out.push_back(*n);
        }
        return n && *n != 0;
    });
}

/// Gives the number of days of a month.
int days_in_month(s64 year, int month) {
    const s64 next = month == 12 ? civil::day_of_civil(year + 1, 1, 1) : civil::day_of_civil(year, month + 1, 1);
    return static_cast<int>(next - civil::day_of_civil(year, month, 1));
}

/// Reads UNTIL: "YYYYMMDD", "YYYYMMDDTHHMMSS" or the same with "Z". A date permits all the events of its day.
bool read_until(std::string_view text, RepeatRule& rule) {
    const bool utc = text.ends_with('Z');
    if (utc) {
        text.remove_suffix(1);
    }
    const bool date_only = text.size() == 8;
    if (!date_only && (text.size() != 15 || text[8] != 'T')) {
        return false;
    }
    const auto part = [&](usize at, usize size, int low, int high) {
        const std::string_view digits = text.substr(at, size);
        const bool all = std::all_of(digits.begin(), digits.end(), [](char c) { return c >= '0' && c <= '9'; });
        return all ? read_number(digits, low, high) : std::nullopt;
    };
    const auto year = part(0, 4, 1, 9999);
    const auto month = part(4, 2, 1, 12);
    const auto day = part(6, 2, 1, 31);
    if (!year || !month || !day || *day > days_in_month(*year, *month) || (date_only && utc)) {
        return false;
    }
    s64 second_of_day = day_s - 1;
    if (!date_only) {
        const auto hour = part(9, 2, 0, 23);
        const auto minute = part(11, 2, 0, 59);
        const auto second = part(13, 2, 0, 59);
        if (!hour || !minute || !second) {
            return false;
        }
        second_of_day = s64{*hour} * 3600 + s64{*minute} * 60 + *second;
    }
    rule.until_s = civil::day_of_civil(*year, *month, *day) * day_s + second_of_day;
    rule.until_utc = utc;
    return true;
}

/// Reads the value of one part of the rule. Gives false when the value is not valid.
bool read_part(std::string_view name, std::string_view value, RepeatRule& rule) {
    if (name == "FREQ") {
        const auto found = std::find(frequency_names.begin(), frequency_names.end(), value);
        rule.frequency = static_cast<Frequency>(found - frequency_names.begin());
        return found != frequency_names.end();
    }
    if (name == "INTERVAL") {
        const auto n = read_number(value, 1, max_interval);
        rule.interval = n.value_or(1);
        return n.has_value();
    }
    if (name == "COUNT") {
        rule.count = read_number(value, 1, max_count);
        return rule.count.has_value();
    }
    if (name == "UNTIL") {
        return read_until(value, rule);
    }
    if (name == "BYMONTH") {
        return read_list(value, [&](std::string_view item) {
            const auto n = read_number(item, 1, 12);
            rule.months.set(static_cast<usize>(n.value_or(0)), n.has_value());
            return n.has_value();
        });
    }
    if (name == "BYMONTHDAY") {
        return read_signed_list(value, 31, rule.month_days);
    }
    if (name == "BYDAY") {
        return read_list(value, [&](std::string_view item) { return read_rule_weekday(item, rule.weekdays); });
    }
    if (name == "BYSETPOS") {
        return read_signed_list(value, 366, rule.positions);
    }
    if (name == "WKST") {
        const auto weekday = read_weekday(value);
        rule.week_start = weekday.value_or(1);
        return weekday.has_value();
    }
    return false;
}

/// Finds the parts that RFC 5545 does not permit together. Gives an empty text for a good rule.
std::string_view rule_problem(const RepeatRule& rule) {
    if (rule.count && rule.until_s) {
        return "A repeat rule has COUNT or UNTIL, not the two.";
    }
    const bool has_ordinal =
        std::any_of(rule.weekdays.begin(), rule.weekdays.end(), [](const RuleWeekday& d) { return d.ordinal != 0; });
    if (has_ordinal && (rule.frequency == Frequency::daily || rule.frequency == Frequency::weekly)) {
        return "A numbered weekday in BYDAY needs FREQ=MONTHLY or FREQ=YEARLY.";
    }
    if (!rule.month_days.empty() && rule.frequency == Frequency::weekly) {
        return "BYMONTHDAY does not go with FREQ=WEEKLY.";
    }
    if (!rule.positions.empty() && rule.months.none() && rule.month_days.empty() && rule.weekdays.empty()) {
        return "BYSETPOS needs BYMONTH, BYMONTHDAY or BYDAY.";
    }
    return {};
}

/// Finds the days of the events of one rule, one period at a time.
class DayFinder {
public:
    /// Takes the rule and the first day of the series. The rule must exist as long as the finder.
    DayFinder(const RepeatRule& rule, s64 first_day) : rule_(rule), first_day_(first_day) {
        first_ = civil::civil_of_day(first_day);
        week_ = first_day - (first_.weekday - rule.week_start + 7) % 7;
    }

    /// Gives a period that is not after the period of a day, to start the search near it.
    [[nodiscard]] s64 period_before(s64 day) const {
        if (day <= first_day_) {
            return 0;
        }
        const civil::Civil date = civil::civil_of_day(day);
        s64 periods = 0;
        switch (rule_.frequency) {
            case Frequency::daily: periods = day - first_day_; break;
            case Frequency::weekly: periods = (day - week_) / 7; break;
            case Frequency::monthly: periods = (date.year - first_.year) * 12 + date.month - first_.month; break;
            case Frequency::yearly: periods = date.year - first_.year; break;
        }
        return periods / rule_.interval;
    }

    /// Finds the days of a period, from 0, in order. Gives the first day of the period, which is not an event in each
    /// case. The days of period 0 can be before the first day of the series.
    s64 find(s64 period, std::vector<s64>& days) const {
        days.clear();
        const s64 step = period * rule_.interval;
        s64 start = 0;
        switch (rule_.frequency) {
            case Frequency::daily:
                start = first_day_ + step;
                add(start, start + 1, false, days);
                break;
            case Frequency::weekly:
                start = week_ + step * 7;
                add(start, start + 7, rule_.weekdays.empty(), days);
                break;
            case Frequency::monthly: {
                const s64 month = first_.year * 12 + first_.month - 1 + step;
                start = add_month(civil::floor_div(month, 12), static_cast<int>(month % 12) + 1, days);
                break;
            }
            case Frequency::yearly: start = add_year(first_.year + step, days); break;
        }
        keep_positions(days);
        return start;
    }

private:
    /// Tells if BYDAY permits a day. The ordinals count in [begin, end).
    [[nodiscard]] bool weekday_matches(s64 day, int weekday, s64 begin, s64 end) const {
        if (rule_.weekdays.empty()) {
            return true;
        }
        const auto from_start = static_cast<int>((day - begin) / 7) + 1;
        const auto from_end = -static_cast<int>((end - 1 - day) / 7) - 1;
        return std::any_of(rule_.weekdays.begin(), rule_.weekdays.end(), [&](const RuleWeekday& d) {
            return d.weekday == weekday && (d.ordinal == 0 || d.ordinal == from_start || d.ordinal == from_end);
        });
    }

    /// Tells if BYMONTHDAY permits a date.
    [[nodiscard]] bool month_day_matches(const civil::Civil& date) const {
        if (rule_.month_days.empty()) {
            return true;
        }
        const int from_end = date.day - days_in_month(date.year, date.month) - 1;
        return std::any_of(rule_.month_days.begin(), rule_.month_days.end(),
                           [&](int d) { return d == date.day || d == from_end; });
    }

    /// Adds the days of [begin, end) that all the BY parts permit. With same_weekday, only the weekday of the first
    /// day of the series.
    void add(s64 begin, s64 end, bool same_weekday, std::vector<s64>& days) const {
        for (s64 day = begin; day < end; ++day) {
            const civil::Civil date = civil::civil_of_day(day);
            if ((rule_.months.none() || rule_.months[static_cast<usize>(date.month)]) &&
                (!same_weekday || date.weekday == first_.weekday) && weekday_matches(day, date.weekday, begin, end) &&
                month_day_matches(date)) {
                days.push_back(day);
            }
        }
    }

    /// Adds the days of a month and gives its first day. Without BYDAY and BYMONTHDAY, the day of the series.
    s64 add_month(s64 year, int month, std::vector<s64>& days) const {
        const s64 begin = civil::day_of_civil(year, month, 1);
        if (rule_.months.any() && !rule_.months[static_cast<usize>(month)]) {
            return begin;
        }
        const int size = days_in_month(year, month);
        if (!rule_.weekdays.empty() || !rule_.month_days.empty()) {
            add(begin, begin + size, false, days);
        } else if (first_.day <= size) {
            days.push_back(begin + first_.day - 1);
        }
        return begin;
    }

    /// Adds the days of a year and gives its first day.
    s64 add_year(s64 year, std::vector<s64>& days) const {
        const s64 begin = civil::day_of_civil(year, 1, 1);
        if (rule_.months.any()) {
            for (int month = 1; month <= 12; ++month) {
                add_month(year, month, days);
            }
        } else if (!rule_.weekdays.empty() || !rule_.month_days.empty()) {
            add(begin, civil::day_of_civil(year + 1, 1, 1), false, days);
        } else {
            add_month(year, first_.month, days);
        }
        return begin;
    }

    /// Keeps only the days of BYSETPOS.
    void keep_positions(std::vector<s64>& days) const {
        if (rule_.positions.empty()) {
            return;
        }
        const auto size = static_cast<int>(days.size());
        std::vector<s64> kept;
        for (int i = 0; i < size; ++i) {
            const bool keep = std::any_of(rule_.positions.begin(), rule_.positions.end(),
                                          [&](int p) { return p == i + 1 || p == i - size; });
            if (keep) {
                kept.push_back(days[static_cast<usize>(i)]);
            }
        }
        days = std::move(kept);
    }

    const RepeatRule& rule_;
    s64 first_day_;
    civil::Civil first_{};
    s64 week_{0};  ///< The first day of the week of first_day_.
};

/// Adds ";NAME=" and the items with "," between them.
template <class Items, class Write>
void add_list(std::string& out, std::string_view name, const Items& items, const Write& write) {
    if (items.empty()) {
        return;
    }
    out += ';';
    out += name;
    char before = '=';
    for (const auto& item : items) {
        out += before;
        out += write(item);
        before = ',';
    }
}

/// Writes a number.
std::string number_text(int n) {
    return std::to_string(n);
}

}  // namespace

/// Reads the parts between ";" in any order. Each part is permitted one time.
Result<RepeatRule> parse_repeat_rule(std::string_view text) {
    const std::string upper = text::ascii_upper(text::trim(text));
    std::string_view rest = upper;
    if (rest.starts_with("RRULE:")) {
        rest.remove_prefix(6);
    }
    RepeatRule rule;
    std::vector<std::string_view> seen;
    while (!rest.empty()) {
        const usize end = std::min(rest.find(';'), rest.size());
        const std::string_view part = rest.substr(0, end);
        rest.remove_prefix(std::min(end + 1, rest.size()));
        const usize equals = std::min(part.find('='), part.size());
        const std::string_view name = part.substr(0, equals);
        const std::string_view value = part.substr(std::min(equals + 1, part.size()));
        const bool finer = name == "FREQ" && (value == "HOURLY" || value == "MINUTELY" || value == "SECONDLY");
        if (finer || name == "BYHOUR" || name == "BYMINUTE" || name == "BYSECOND" || name == "BYWEEKNO" ||
            name == "BYYEARDAY") {
            return fail(ErrorCode::unsupported, "The part \"" + std::string(part) + "\" of a repeat rule is not used.");
        }
        if (std::find(seen.begin(), seen.end(), name) != seen.end() || !read_part(name, value, rule)) {
            return fail(ErrorCode::invalid_argument,
                        "The part \"" + std::string(part) + "\" of the repeat rule is not valid.");
        }
        seen.push_back(name);
    }
    if (std::find(seen.begin(), seen.end(), "FREQ") == seen.end()) {
        return fail(ErrorCode::invalid_argument, "A repeat rule needs FREQ.");
    }
    if (const std::string_view problem = rule_problem(rule); !problem.empty()) {
        return fail(ErrorCode::invalid_argument, std::string(problem));
    }
    return rule;
}

/// Leaves out the parts that have their default.
std::string to_text(const RepeatRule& rule) {
    std::string out = "FREQ=";
    out += frequency_names[static_cast<usize>(rule.frequency)];
    if (rule.interval != 1) {
        out += ";INTERVAL=" + std::to_string(rule.interval);
    }
    if (rule.count) {
        out += ";COUNT=" + std::to_string(*rule.count);
    }
    if (rule.until_s) {
        const auto [day, second] = civil::split_seconds(*rule.until_s);
        const civil::Civil date = civil::civil_of_day(day);
        std::array<char, 40> buffer{};
        std::snprintf(buffer.data(), buffer.size(), ";UNTIL=%04d%02d%02dT%02d%02d%02d", static_cast<int>(date.year),
                      date.month, date.day, static_cast<int>(second / 3600), static_cast<int>(second / 60 % 60),
                      static_cast<int>(second % 60));
        out += buffer.data();
        out += rule.until_utc ? "Z" : "";
    }
    std::vector<int> months;
    for (int month = 1; month <= 12; ++month) {
        if (rule.months[static_cast<usize>(month)]) {
            months.push_back(month);
        }
    }
    add_list(out, "BYMONTH", months, number_text);
    add_list(out, "BYMONTHDAY", rule.month_days, number_text);
    add_list(out, "BYDAY", rule.weekdays, [](const RuleWeekday& d) {
        return (d.ordinal != 0 ? std::to_string(d.ordinal) : std::string()) +
               std::string(day_names[static_cast<usize>(d.weekday)]);
    });
    add_list(out, "BYSETPOS", rule.positions, number_text);
    if (rule.week_start != 1) {
        out += ";WKST=";
        out += day_names[static_cast<usize>(rule.week_start)];
    }
    return out;
}

/// Finds the number of the weekday from the day of the month.
RepeatRule monthly_weekday_rule(s64 day) {
    const civil::Civil date = civil::civil_of_day(day);
    const int number = (date.day - 1) / 7 + 1;
    RepeatRule rule;
    rule.frequency = Frequency::monthly;
    rule.weekdays = {{date.weekday, number > 4 ? -1 : number}};
    return rule;
}

/// Walks the periods of the rule. A rule with COUNT starts at the first period, because it counts all the events.
/// Other rules start near from_s, so that an old series costs no more than a new one.
std::vector<s64> repeat_times(const RepeatRule& rule, s64 first_s, const TimeZone& zone, s64 from_s, s64 to_s) {
    std::vector<s64> times;
    if (to_s <= from_s || to_s <= first_s) {
        return times;
    }
    const auto [first_day, second_of_day] = civil::split_seconds(first_s);
    const DayFinder finder(rule, first_day);
    const s64 last_day = civil::floor_div(to_s, day_s);
    std::vector<s64> days;
    int found = 0;
    for (s64 period = rule.count ? 0 : finder.period_before(civil::floor_div(from_s, day_s));; ++period) {
        if (finder.find(period, days) > last_day) {
            return times;
        }
        for (const s64 day : days) {
            const s64 time = day * day_s + second_of_day;
            if (time < first_s) {
                continue;
            }
            if (time >= to_s || (rule.count && found == *rule.count) ||
                (rule.until_s && (rule.until_utc ? zone.to_utc_s(time) : time) > *rule.until_s)) {
                return times;
            }
            ++found;
            if (time >= from_s) {
                times.push_back(time);
            }
        }
    }
}

}  // namespace dc
