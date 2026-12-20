// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/types.hpp>

#include "xml.hpp"

#include <array>
#include <chrono>
#include <cstdlib>

namespace dc::object::detail {

namespace {

/// Reads a number of a fixed count of digits. Gives no value when a character is not a digit.
std::optional<int> digits_at(std::string_view text, usize pos, usize count) {
    if (pos + count > text.size()) {
        return std::nullopt;
    }
    int value = 0;
    for (usize i = pos; i < pos + count; ++i) {
        if (text[i] < '0' || text[i] > '9') {
            return std::nullopt;
        }
        value = value * 10 + (text[i] - '0');
    }
    return value;
}

/// Gives the milliseconds since 1970 of a date and a time (UTC), or no value for a bad date.
std::optional<s64> to_ms(int year, int month, int day, int hour, int minute, int second, int ms) {
    const std::chrono::year_month_day ymd{std::chrono::year{year}, std::chrono::month{static_cast<unsigned>(month)},
                                          std::chrono::day{static_cast<unsigned>(day)}};
    if (!ymd.ok() || hour > 23 || minute > 59 || second > 60) {
        return std::nullopt;
    }
    const auto days = std::chrono::sys_days{ymd}.time_since_epoch().count();
    return ((static_cast<s64>(days) * 24 + hour) * 60 + minute) * 60000 + static_cast<s64>(second) * 1000 + ms;
}

}  // namespace

/// Gives the content of each element with a name, in order.
std::vector<std::string_view> xml_elements(std::string_view xml, std::string_view name) {
    std::vector<std::string_view> out;
    const std::string open = "<" + std::string(name);
    const std::string close = "</" + std::string(name) + ">";
    usize pos = 0;
    while (true) {
        auto start = xml.find(open, pos);
        if (start == std::string_view::npos) {
            break;
        }
        const auto after = start + open.size();
        if (after >= xml.size()) {
            break;
        }
        const char next = xml[after];
        if (next != '>' && next != ' ' && next != '/' && next != '\t' && next != '\r' && next != '\n') {
            pos = after;  // A longer name with the same start, for example <KeyCount> for <Key>.
            continue;
        }
        const auto tag_end = xml.find('>', after);
        if (tag_end == std::string_view::npos) {
            break;
        }
        if (xml[tag_end - 1] == '/') {
            out.emplace_back();  // An empty element: <Name/>.
            pos = tag_end + 1;
            continue;
        }
        const auto end = xml.find(close, tag_end + 1);
        if (end == std::string_view::npos) {
            break;
        }
        out.push_back(xml.substr(tag_end + 1, end - tag_end - 1));
        pos = end + close.size();
    }
    return out;
}

/// Gives the text of the first element with a name.
std::string xml_text(std::string_view xml, std::string_view name) {
    const auto elements = xml_elements(xml, name);
    return elements.empty() ? std::string() : xml_unescape(elements.front());
}

/// Reads a time in the ISO 8601 form of the S3 API.
std::optional<s64> parse_iso_time(std::string_view text) {
    // 2009-10-12T17:50:30.000Z; the fraction is optional.
    const auto year = digits_at(text, 0, 4);
    const auto month = digits_at(text, 5, 2);
    const auto day = digits_at(text, 8, 2);
    const auto hour = digits_at(text, 11, 2);
    const auto minute = digits_at(text, 14, 2);
    const auto second = digits_at(text, 17, 2);
    if (!year || !month || !day || !hour || !minute || !second || text[4] != '-' || text[7] != '-' ||
        (text[10] != 'T' && text[10] != 't' && text[10] != ' ') || text[13] != ':' || text[16] != ':') {
        return std::nullopt;
    }
    int ms = 0;
    usize pos = 19;
    if (pos < text.size() && text[pos] == '.') {
        int scale = 100;
        for (++pos; pos < text.size() && text[pos] >= '0' && text[pos] <= '9'; ++pos) {
            ms += (text[pos] - '0') * scale;
            scale /= 10;
        }
    }
    if (pos >= text.size() || (text[pos] != 'Z' && text[pos] != 'z')) {
        return std::nullopt;
    }
    return to_ms(*year, *month, *day, *hour, *minute, *second, ms);
}

/// Reads an HTTP date.
std::optional<s64> parse_http_date(std::string_view text) {
    // Wed, 12 Oct 2009 17:50:00 GMT
    static constexpr std::array<std::string_view, 12> months{"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                                             "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    const auto comma = text.find(", ");
    if (comma == std::string_view::npos || text.size() < comma + 26) {
        return std::nullopt;
    }
    const std::string_view rest = text.substr(comma + 2);
    const auto day = digits_at(rest, 0, 2);
    const auto year = digits_at(rest, 7, 4);
    const auto hour = digits_at(rest, 12, 2);
    const auto minute = digits_at(rest, 15, 2);
    const auto second = digits_at(rest, 18, 2);
    if (!day || !year || !hour || !minute || !second || rest.substr(21, 3) != "GMT") {
        return std::nullopt;
    }
    int month = 0;
    for (usize i = 0; i < months.size(); ++i) {
        if (rest.substr(3, 3) == months[i]) {
            month = static_cast<int>(i) + 1;
        }
    }
    if (month == 0) {
        return std::nullopt;
    }
    return to_ms(*year, month, *day, *hour, *minute, *second, 0);
}

}  // namespace dc::object::detail
