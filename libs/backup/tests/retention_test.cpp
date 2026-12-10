// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/backup/retention.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <vector>

namespace {

using dc::ErrorCode;
using dc::backup::archives_to_keep;
using dc::backup::RetentionPolicy;
using dc::backup::TimeZone;

constexpr std::int64_t day_ms = 86400000;
constexpr std::int64_t first_ms = 1767580200000;  // 2026-01-05T02:30Z, a Monday.

/// The retention JSON keeps the defaults for missing fields, and refuses wrong values.
TEST(Retention, Json) {
    auto empty = dc::backup::parse_retention("");
    ASSERT_TRUE(empty.ok());
    EXPECT_EQ(empty.value().daily, 7);
    EXPECT_EQ(empty.value().weekly, 4);
    EXPECT_EQ(empty.value().monthly, 12);
    EXPECT_EQ(empty.value().deleted_asset_days, 30);
    auto some = dc::backup::parse_retention(R"({"daily": 3, "monthly": 0})");
    ASSERT_TRUE(some.ok());
    EXPECT_EQ(some.value().daily, 3);
    EXPECT_EQ(some.value().weekly, 4);
    EXPECT_EQ(some.value().monthly, 0);
    EXPECT_EQ(dc::backup::parse_retention(dc::backup::retention_json(some.value())).value().daily, 3);
    for (const char* bad : {"[]", "{", R"({"daily": -1})", R"({"weekly": 1.5})", R"({"monthly": "12"})"}) {
        EXPECT_EQ(dc::backup::parse_retention(bad).error().code, ErrorCode::invalid_argument) << bad;
    }
}

/// With one archive each day for 400 days, the plan keeps 7 days, the Mondays of 4 weeks and the
/// first days of 12 months.
TEST(Retention, DailyWeeklyMonthly) {
    std::vector<std::int64_t> times;
    for (int d = 0; d < 400; ++d) {
        times.push_back(first_ms + d * day_ms);
    }
    std::reverse(times.begin(), times.end());
    const auto kept = archives_to_keep(times, RetentionPolicy{}, TimeZone::utc());
    ASSERT_EQ(kept.size(), 21U);
    EXPECT_EQ(kept.front(), first_ms + 399 * day_ms);  // The newest, 2027-02-08.
    EXPECT_TRUE(std::is_sorted(kept.begin(), kept.end(), std::greater<>()));
    for (int d = 393; d < 400; ++d) {
        EXPECT_NE(std::find(kept.begin(), kept.end(), first_ms + d * day_ms), kept.end()) << d;
    }
    // The Mondays 2027-01-18 and 2027-01-25 (days 378 and 385), and 2027-02-01 (day 392).
    for (int d : {378, 385, 392}) {
        EXPECT_NE(std::find(kept.begin(), kept.end(), first_ms + d * day_ms), kept.end()) << d;
    }
    // The oldest kept archive is the first of March 2026 (day 55).
    EXPECT_EQ(kept.back(), first_ms + 55 * day_ms);
}

/// The last archive of a day is the daily archive, and the first of a week is the weekly archive.
TEST(Retention, FirstAndLastOfPeriod) {
    const std::int64_t monday = first_ms - 2 * 3600 * 1000;  // 00:30Z.
    const std::vector<std::int64_t> times = {monday, monday + 3600000, monday + 7200000};
    RetentionPolicy daily_only{1, 0, 0, 30};
    EXPECT_EQ(archives_to_keep(times, daily_only, TimeZone::utc()), (std::vector<std::int64_t>{monday + 7200000}));
    RetentionPolicy weekly_only{0, 1, 0, 30};
    EXPECT_EQ(archives_to_keep(times, weekly_only, TimeZone::utc()),
              (std::vector<std::int64_t>{monday + 7200000, monday}));
    // In UTC-01:00, the first archive is on Sunday, so it is in the week before.
    auto west = TimeZone::find("-01:00");
    ASSERT_TRUE(west.ok());
    RetentionPolicy two_weeks{0, 2, 0, 30};
    EXPECT_EQ(archives_to_keep(times, two_weeks, west.value()),
              (std::vector<std::int64_t>{monday + 7200000, monday + 3600000, monday}));
    EXPECT_TRUE(archives_to_keep({}, RetentionPolicy{}, TimeZone::utc()).empty());
}

/// The replicas of a deleted asset stay for the days of the policy.
TEST(Retention, DeletedAssets) {
    RetentionPolicy policy;
    EXPECT_FALSE(dc::backup::deleted_asset_expired(0, 30 * day_ms - 1, policy));
    EXPECT_TRUE(dc::backup::deleted_asset_expired(0, 30 * day_ms, policy));
}

}  // namespace
