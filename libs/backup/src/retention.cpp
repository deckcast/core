// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/backup/retention.hpp>

#include "civil.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <functional>
#include <set>

namespace dc::backup {

namespace {

/// Gives the local day number of a UTC time in milliseconds.
std::int64_t local_day(std::int64_t time_ms, const TimeZone& zone) {
    const std::int64_t s = detail::floor_div(time_ms, 1000);
    return detail::floor_div(s + zone.offset_s(s), 86400);
}

/// Keeps one archive for each of the newest periods. times is sorted newest first. pick_first
/// selects the first (oldest) archive of a period, else the last (newest).
void keep_by_period(const std::vector<std::int64_t>& times, int count, bool pick_first,
                    const std::function<std::int64_t(std::int64_t)>& period_of, std::set<std::int64_t>& keep) {
    if (count <= 0) {
        return;
    }
    int periods = 0;
    std::size_t i = 0;
    while (i < times.size() && periods < count) {
        const std::int64_t period = period_of(times[i]);
        std::size_t j = i;
        while (j + 1 < times.size() && period_of(times[j + 1]) == period) {
            ++j;
        }
        // times[i] is the newest of the period and times[j] the oldest.
        keep.insert(pick_first ? times[j] : times[i]);
        ++periods;
        i = j + 1;
    }
}

}  // namespace

/// Reads the fields that are there, and keeps the defaults for the others.
Result<RetentionPolicy> parse_retention(std::string_view json) {
    RetentionPolicy policy;
    if (json.find_first_not_of(" \t\r\n") == std::string_view::npos) {
        return policy;
    }
    const auto value = nlohmann::json::parse(json, nullptr, false);
    if (value.is_discarded() || !value.is_object()) {
        return fail(ErrorCode::invalid_argument, "The retention of a backup plan is not a JSON object.");
    }
    const std::pair<const char*, int*> fields[] = {{"daily", &policy.daily},
                                                   {"weekly", &policy.weekly},
                                                   {"monthly", &policy.monthly},
                                                   {"deleted_asset_days", &policy.deleted_asset_days}};
    for (const auto& [name, target] : fields) {
        const auto it = value.find(name);
        if (it == value.end()) {
            continue;
        }
        if (!it->is_number_integer() || it->get<std::int64_t>() < 0 || it->get<std::int64_t>() > 100000) {
            return fail(ErrorCode::invalid_argument,
                        std::string("The retention field \"") + name + "\" must be an integer from 0 to 100000.");
        }
        *target = it->get<int>();
    }
    return policy;
}

/// Writes all fields.
std::string retention_json(const RetentionPolicy& policy) {
    return nlohmann::json{{"daily", policy.daily},
                          {"weekly", policy.weekly},
                          {"monthly", policy.monthly},
                          {"deleted_asset_days", policy.deleted_asset_days}}
        .dump();
}

/// Applies the daily, weekly and monthly rules, and keeps the newest archive.
std::vector<std::int64_t> archives_to_keep(std::span<const std::int64_t> archive_times_ms,
                                           const RetentionPolicy& policy, const TimeZone& zone) {
    std::vector<std::int64_t> times(archive_times_ms.begin(), archive_times_ms.end());
    std::sort(times.begin(), times.end(), std::greater<>());
    times.erase(std::unique(times.begin(), times.end()), times.end());
    std::set<std::int64_t> keep;
    if (times.empty()) {
        return {};
    }
    keep.insert(times.front());
    const auto day = [&](std::int64_t t) { return local_day(t, zone); };
    // Day 0 (1970-01-01) was a Thursday, so day + 3 starts each week on a Monday.
    const auto week = [&](std::int64_t t) { return detail::floor_div(local_day(t, zone) + 3, 7); };
    const auto month = [&](std::int64_t t) {
        const auto date = detail::civil_of_day(local_day(t, zone));
        return date.year * 12 + date.month - 1;
    };
    keep_by_period(times, policy.daily, false, day, keep);
    keep_by_period(times, policy.weekly, true, week, keep);
    keep_by_period(times, policy.monthly, true, month, keep);
    return {keep.rbegin(), keep.rend()};
}

/// Compares the age of the deletion with the days of the policy.
bool deleted_asset_expired(std::int64_t deleted_ms, std::int64_t now_ms, const RetentionPolicy& policy) noexcept {
    return now_ms - deleted_ms >= std::int64_t{policy.deleted_asset_days} * 86'400'000;
}

}  // namespace dc::backup
