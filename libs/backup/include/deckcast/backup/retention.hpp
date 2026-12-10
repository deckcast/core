// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The retention of database archives (asset storage spec, section 17.5): which archives a backup
/// plan keeps, by day, week and month.

#include <deckcast/backup/schedule.hpp>
#include <deckcast/base/result.hpp>

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace dc::backup {

/// How many archives a plan keeps, and how long the replicas of deleted assets stay.
struct RetentionPolicy {
    int daily{7};                ///< The last archive of each of the last N days that have archives.
    int weekly{4};               ///< The first archive of each of the last N weeks (Monday to Sunday).
    int monthly{12};             ///< The first archive of each of the last N months.
    int deleted_asset_days{30};  ///< Days that the backup replicas of a deleted asset stay.
};

/// Reads the retention JSON of a plan, for example {"daily": 7, "weekly": 4, "monthly": 12,
/// "deleted_asset_days": 30}. A missing field keeps its default. Empty text gives the defaults.
/// A negative value or a field that is not an integer gives ErrorCode::invalid_argument.
[[nodiscard]] Result<RetentionPolicy> parse_retention(std::string_view json);

/// Gives the retention as JSON text, with all fields.
[[nodiscard]] std::string retention_json(const RetentionPolicy& policy);

/// Gives the times (milliseconds since 1970, UTC) of the archives to keep, newest first. Days,
/// weeks and months are in the time zone of the plan. An archive that one rule keeps is kept, also
/// when other rules do not keep it. The newest archive is always kept.
[[nodiscard]] std::vector<std::int64_t> archives_to_keep(std::span<const std::int64_t> archive_times_ms,
                                                         const RetentionPolicy& policy, const TimeZone& zone);

/// Tells if the backup replicas of an asset that was deleted at deleted_ms can be removed at now_ms.
[[nodiscard]] bool deleted_asset_expired(std::int64_t deleted_ms, std::int64_t now_ms,
                                         const RetentionPolicy& policy) noexcept;

}  // namespace dc::backup
