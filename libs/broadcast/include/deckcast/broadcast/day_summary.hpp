// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The summary of an as-run log: how many items played, and how far the times were from the plan.

#include <deckcast/base/time_zone.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/broadcast/as_run.hpp>
#include <deckcast/broadcast/rundown.hpp>

#include <optional>
#include <span>
#include <vector>

namespace dc::broadcast {

/// A start that is not farther from the plan than this is on time.
inline constexpr s64 on_time_ms = 1'000;

/// The largest difference from the plan in one hour.
struct HourDrift {
    s64 hour_ms{0};   ///< The start of the hour, UTC.
    s64 drift_ms{0};  ///< The real start less the planned start. Positive is late.
};

/// The numbers of one day.
struct DaySummary {
    usize aired{0};                ///< The items that played, with the items that were cut.
    usize not_planned{0};          ///< The items that played and were not in the rundown.
    usize not_aired{0};            ///< The items that were skipped or failed.
    usize adverts{0};              ///< All the adverts of the log.
    usize adverts_aired{0};        ///< The adverts that played.
    usize hard_starts{0};          ///< The hard starts of the rundown that the log contains.
    usize hard_starts_on_time{0};  ///< The hard starts that were on time.
    std::vector<HourDrift> hours;  ///< One value for each local hour that has a planned item that played.
};

/// Gives the real start less the planned start, or nothing for an item that was not planned or did not play.
[[nodiscard]] std::optional<s64> difference_ms(const AsRunEntry& entry) noexcept;

/// Tells if a person should look at an entry: it did not play to its end, was not planned, or was not on time.
[[nodiscard]] bool differs(const AsRunEntry& entry) noexcept;

/// Adds the entries of a log. rundown has the items of the same time. The zone gives the local hours.
[[nodiscard]] DaySummary summarize(std::span<const AsRunEntry> entries, std::span<const RundownItem> rundown,
                                   const TimeZone& zone);

}  // namespace dc::broadcast
