// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/venue_ui/night_text.hpp>

#include <deckcast/base/civil.hpp>
#include <deckcast/ui/schedule.hpp>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <utility>

namespace dc::venue_ui {

namespace {

constexpr s64 minute_ms = 60'000;
constexpr s64 hour_s = 3'600;
constexpr s64 day_s = 86'400;

/// Gives the local time in seconds.
s64 local_of(const TimeZone& zone, s64 time_ms) {
    return zone.to_local_s(civil::floor_div(time_ms, 1000));
}

/// Reads a time of day in minutes after midnight. The hour is necessary, and the minutes and AM or PM are optional.
std::optional<int> parse_minutes(std::string_view text) {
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
    const auto number = [](std::string_view digits) {
        const bool ok = !digits.empty() && digits.size() <= 2 &&
                        std::ranges::all_of(digits, [](char c) { return c >= '0' && c <= '9'; });
        int value = 0;
        for (const char c : digits) {
            value = value * 10 + (c - '0');
        }
        return ok ? std::optional(value) : std::nullopt;
    };
    const usize colon = t.find(':');
    const auto hours = number(std::string_view(t).substr(0, colon));
    const auto minutes = colon == std::string::npos ? std::optional(0) : number(std::string_view(t).substr(colon + 1));
    if (!hours || !minutes || *minutes > 59) {
        return std::nullopt;
    }
    int h = *hours;
    if (pm || am) {
        if (h < 1 || h > 12) {
            return std::nullopt;
        }
        h = h % 12 + (pm ? 12 : 0);
    }
    return h <= 23 ? std::optional(h * 60 + *minutes) : std::nullopt;
}

}  // namespace

/// Keeps the zone.
VenueClock::VenueClock(TimeZone zone, bool hours_24) : zone_(std::move(zone)), hours_24_(hours_24) {}

/// Writes the hour with two digits only on a clock with 24 hours.
std::string VenueClock::time(s64 time_ms) const {
    const int minutes = static_cast<int>(civil::split_seconds(local_of(zone_, time_ms)).second / 60);
    if (hours_24_) {
        return ui::time_text(minutes);
    }
    const int h = minutes / 60;
    char text[24];
    std::snprintf(text, sizeof(text), "%d:%02d %s", (h + 11) % 12 + 1, minutes % 60, h >= 12 ? "PM" : "AM");
    return text;
}

/// Uses the names of dc_ui.
std::string VenueClock::date(s64 time_ms) const {
    const ui::Date d = ui::Date::from_days(day(time_ms));
    return std::string(ui::weekday_name(d.weekday())) + " " + std::to_string(d.day) + " " + ui::month_name(d.month);
}

/// Uses the clock of the venue.
s64 VenueClock::day(s64 time_ms) const {
    return civil::split_seconds(local_of(zone_, time_ms)).first;
}

/// Adds the rest of the hour to the UTC time, so that a clock change cannot give an earlier time.
s64 VenueClock::next_hour(s64 time_ms) const {
    const s64 seconds = -civil::floor_div(-time_ms, 1000);
    const s64 past = civil::split_seconds(zone_.to_local_s(seconds)).second % hour_s;
    return (seconds + (past == 0 ? 0 : hour_s - past)) * 1000;
}

/// Reads the text and adds it to the date.
std::optional<s64> VenueClock::parse(std::string_view text, s64 day) const {
    const auto minutes = parse_minutes(text);
    return minutes ? std::optional(zone_.to_utc_s(day * day_s + *minutes * 60) * 1000) : std::nullopt;
}

/// Tries the date of the start, then the next date.
std::optional<s64> VenueClock::parse_after(std::string_view text, s64 start_ms) const {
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

/// Writes the first letter as a capital, so that a program that the kit does not know has a name too.
std::string program_name(std::string_view app) {
    if (app.empty()) {
        return "Any program";
    }
    std::string name(app);
    name[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(name[0])));
    return name;
}

/// Gives the text of the kind.
const char* name_of(venue::BlockKind kind) noexcept {
    using enum venue::BlockKind;
    switch (kind) {
        case other: return "Other";
        case doors: return "Doors";
        case karaoke: return "Karaoke";
        case quiz: return "Quiz";
        case dj_set: return "DJ set";
        case jukebox: return "Jukebox";
        case pause: return "Break";
    }
    return "Other";
}

/// Gives the text of the kind.
const char* name_of(venue::MomentKind kind) noexcept {
    using enum venue::MomentKind;
    switch (kind) {
        case note: return "Note";
        case message: return "Message";
        case sign_up_open: return "Sign-up opens";
        case sign_up_close: return "Sign-up closes";
        case requests_open: return "Requests open";
        case requests_close: return "Requests close";
        case house_lights: return "House lights";
    }
    return "Note";
}

/// Gives the text of the state.
const char* name_of(venue::MomentState state) noexcept {
    using enum venue::MomentState;
    switch (state) {
        case waiting: return "waiting";
        case done: return "done";
        case skipped: return "skipped";
    }
    return "waiting";
}

/// Uses the title that the person gave.
std::string title_of(const venue::NightBlock& block) {
    return block.title.empty() ? name_of(block.kind) : block.title;
}

/// Tells first if the night is late, then what comes next.
std::string status_text(const venue::NightPlan& plan, s64 now_ms, const VenueClock& clock) {
    if (now_ms >= plan.night.ends_ms && plan.current_block(now_ms) == nullptr) {
        return "The night is over.";
    }
    if (now_ms < plan.night.starts_ms) {
        return "The night starts on " + clock.date(plan.night.starts_ms) + " at " + clock.time(plan.night.starts_ms) +
               ".";
    }
    const s64 late = plan.late_ms(now_ms);
    std::string text = late >= minute_ms ? duration_text(late) + " late." : "On time.";
    if (const venue::NightBlock* next = plan.next_block(now_ms)) {
        text += " " + title_of(*next) +
                (next->starts_ms > now_ms ? " starts in " + duration_text(next->starts_ms - now_ms) : " waits") + ".";
    } else if (const venue::NightBlock* current = plan.current_block(now_ms)) {
        text += " " + title_of(*current) + " ends in " + duration_text(current->ends_ms - now_ms) + ".";
    }
    return text;
}

/// Finds the row of the problem, because a problem has only its ID.
std::string problem_text(const venue::NightPlan& plan, const VenueClock& clock) {
    using enum venue::PlanProblem::Kind;
    const auto problems = plan.problems();
    if (problems.empty()) {
        return {};
    }
    const venue::PlanProblem& p = problems.front();
    if (p.kind == moment_outside) {
        const auto moment = std::ranges::find(plan.moments, p.row, &venue::NightMoment::id);
        return moment == plan.moments.end() ? std::string()
                                            : "The moment at " + clock.time(moment->at_ms) + " is outside the night.";
    }
    const auto block = std::ranges::find(plan.blocks, p.row, &venue::NightBlock::id);
    if (block == plan.blocks.end()) {
        return {};
    }
    const std::string title = title_of(*block);
    const std::string size = duration_text(p.size_ms);
    switch (p.kind) {
        case empty_block: return title + " has no length.";
        case overlap: return title + " starts " + size + " before the block before it ends.";
        case gap: return "Nothing is planned for " + size + " before " + title + ".";
        case outside_night: return size + " of " + title + " is outside the night.";
        case moment_outside: break;
    }
    return {};
}

}  // namespace dc::venue_ui
