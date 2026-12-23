// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/venue/night_series.hpp>

#include <deckcast/base/civil.hpp>

#include <utility>

namespace dc::venue {

namespace {

constexpr s64 day_s = 86'400;

/// Gives the seconds of a time in milliseconds, rounded down.
constexpr s64 to_seconds(s64 time_ms) noexcept {
    return civil::floor_div(time_ms, 1000);
}

}  // namespace

/// Keeps the parts.
NightCalendar::NightCalendar(NightSeries series, TimeZone zone, RepeatRule rule)
    : series_(std::move(series)), zone_(std::move(zone)), rule_(std::move(rule)) {}

/// Reads the two texts one time, because the other functions use them for each night.
Result<NightCalendar> NightCalendar::of(NightSeries series) {
    auto zone = TimeZone::find(series.zone);
    if (!zone) {
        return zone.error();
    }
    auto rule = parse_repeat_rule(series.rule);
    if (!rule) {
        return rule.error();
    }
    return NightCalendar(std::move(series), std::move(zone).value(), std::move(rule).value());
}

/// Uses the clock of the venue.
s64 NightCalendar::day_of(s64 time_ms) const {
    return civil::split_seconds(zone_.to_local_s(to_seconds(time_ms))).first;
}

/// Moves the local time by full days. The milliseconds stay.
s64 NightCalendar::move(s64 time_ms, s64 day) const {
    const s64 seconds = to_seconds(time_ms);
    const s64 days = day - day_of(series_.model.starts_ms);
    return zone_.to_utc_s(zone_.to_local_s(seconds) + days * day_s) * 1000 + (time_ms - seconds * 1000);
}

/// Moves the two times of the night.
PlannedNight NightCalendar::copy_night(s64 day) const {
    PlannedNight planned{series_.id, day, series_.model};
    planned.night.id = 0;
    planned.night.starts_ms = move(series_.model.starts_ms, day);
    planned.night.ends_ms = move(series_.model.ends_ms, day);
    return planned;
}

/// Asks the rule for the events of one day.
std::optional<PlannedNight> NightCalendar::on(s64 day) const {
    const s64 first_s = zone_.to_local_s(to_seconds(series_.model.starts_ms));
    if (repeat_times(rule_, first_s, zone_, day * day_s, (day + 1) * day_s).empty()) {
        return std::nullopt;
    }
    PlannedNight planned = copy_night(day);
    // A night can be fully in the hour that does not exist when the clocks go forward.
    return planned.night.ends_ms > planned.night.starts_ms ? std::optional(std::move(planned)) : std::nullopt;
}

/// Starts the search one night and one day early, for a night that started before from_ms.
std::vector<PlannedNight> NightCalendar::between(s64 from_ms, s64 to_ms) const {
    const Night& model = series_.model;
    const s64 first_s = zone_.to_local_s(to_seconds(model.starts_ms));
    const s64 from_s = zone_.to_local_s(to_seconds(from_ms - (model.ends_ms - model.starts_ms))) - day_s;
    const s64 to_s = zone_.to_local_s(to_seconds(to_ms)) + day_s;
    std::vector<PlannedNight> nights;
    for (const s64 local_s : repeat_times(rule_, first_s, zone_, from_s, to_s)) {
        PlannedNight planned = copy_night(civil::split_seconds(local_s).first);
        const Night& night = planned.night;
        if (night.starts_ms < to_ms && night.ends_ms > from_ms && night.ends_ms > night.starts_ms) {
            nights.push_back(std::move(planned));
        }
    }
    return nights;
}

/// Sets the IDs to 0, because the rows are new.
NightPlan NightCalendar::copy_to(s64 day, const NightPlan& model) const {
    NightPlan plan;
    plan.night = copy_night(day).night;
    for (NightBlock block : model.blocks) {
        block.id = 0;
        block.night = 0;
        block.starts_ms = move(block.starts_ms, day);
        block.ends_ms = move(block.ends_ms, day);
        if (block.ends_ms > block.starts_ms) {
            plan.blocks.push_back(std::move(block));
        }
    }
    for (NightMoment moment : model.moments) {
        moment.id = 0;
        moment.night = 0;
        moment.at_ms = move(moment.at_ms, day);
        moment.state = MomentState::waiting;
        plan.moments.push_back(std::move(moment));
    }
    return plan;
}

}  // namespace dc::venue
