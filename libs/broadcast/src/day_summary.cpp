// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/broadcast/day_summary.hpp>

#include <deckcast/base/civil.hpp>

#include <cstdlib>
#include <unordered_set>

namespace dc::broadcast {

namespace {

constexpr s64 hour_s = 3600;

/// Tells if an item played.
bool aired(const AsRunEntry& entry) noexcept {
    return entry.state == AsRunState::played || entry.state == AsRunState::cut;
}

/// Gives the start of the local hour of a time.
s64 local_hour_ms(s64 ms, const TimeZone& zone) {
    const s64 utc_s = civil::floor_div(ms, 1000);
    const s64 local_s = zone.to_local_s(utc_s);
    return (utc_s - (local_s - civil::floor_div(local_s, hour_s) * hour_s)) * 1000;
}

}  // namespace

/// An item without a plan has the planned time 0.
std::optional<s64> difference_ms(const AsRunEntry& entry) noexcept {
    return entry.planned_ms != 0 && aired(entry) ? std::optional(entry.starts_ms - entry.planned_ms) : std::nullopt;
}

/// A cut is a part of the plan only for the playout, not for the person who reads the log.
bool differs(const AsRunEntry& entry) noexcept {
    const auto difference = difference_ms(entry);
    return entry.state != AsRunState::played || !difference || std::llabs(*difference) > on_time_ms;
}

/// Goes through the log one time.
DaySummary summarize(std::span<const AsRunEntry> entries, std::span<const RundownItem> rundown, const TimeZone& zone) {
    std::unordered_set<s64> hard;
    for (const RundownItem& item : rundown) {
        if (item.start == StartMode::hard && !item.secondary()) {
            hard.insert(item.starts_ms);
        }
    }
    DaySummary out;
    for (const AsRunEntry& entry : entries) {
        const bool played = aired(entry);
        const bool advert = entry.kind == ItemKind::advert;
        out.aired += played ? 1U : 0U;
        out.not_aired += played ? 0U : 1U;
        out.not_planned += played && entry.planned_ms == 0 ? 1U : 0U;
        out.adverts += advert ? 1U : 0U;
        out.adverts_aired += advert && played ? 1U : 0U;
        const auto difference = difference_ms(entry);
        // A graphic can have the same start as its item.
        if (!info_of(entry.kind).secondary && hard.erase(entry.planned_ms) > 0) {
            ++out.hard_starts;
            out.hard_starts_on_time += difference && std::llabs(*difference) <= on_time_ms ? 1U : 0U;
        }
        if (!difference) {
            continue;
        }
        const s64 hour_ms = local_hour_ms(entry.planned_ms, zone);
        if (out.hours.empty() || out.hours.back().hour_ms < hour_ms) {
            out.hours.push_back({hour_ms, *difference});
        } else if (std::llabs(*difference) > std::llabs(out.hours.back().drift_ms)) {
            out.hours.back().drift_ms = *difference;
        }
    }
    return out;
}

}  // namespace dc::broadcast
