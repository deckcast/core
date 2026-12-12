// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/backup/schedule.hpp>

#include <deckcast/base/types.hpp>

#include <gtest/gtest.h>

#include <string>

using dc::s64;

namespace {

using dc::ErrorCode;
using dc::backup::next_run_ms;
using dc::backup::parse_cron;
using dc::backup::TimeZone;

constexpr s64 now_ms = 1796891405000;  // 2026-12-10T08:30:05Z, a Thursday.

/// Gives the next run in UTC after a time, or -1 after an error.
s64 next_utc(const std::string& cron, s64 after_ms) {
    auto schedule = parse_cron(cron);
    EXPECT_TRUE(schedule.ok()) << cron;
    if (!schedule.ok()) {
        return -1;
    }
    auto next = next_run_ms(schedule.value(), TimeZone::utc(), after_ms);
    return next.ok() ? next.value() : -1;
}

/// The fields, ranges, steps, lists and names give the next run.
TEST(CronSchedule, NextRunUtc) {
    EXPECT_EQ(next_utc("30 2 * * *", now_ms), 1796956200000);    // 2026-12-11T02:30Z.
    EXPECT_EQ(next_utc("*/15 * * * *", now_ms), 1796892300000);  // 08:45.
    EXPECT_EQ(next_utc("0 4 * * SUN", now_ms), 1797134400000);   // Sunday 2026-12-13T04:00Z.
    EXPECT_EQ(next_utc("0 4 * * 7", now_ms), 1797134400000);     // 7 is also Sunday.
    EXPECT_EQ(next_utc("0 0 1 jan *", now_ms), 1798761600000);   // 2027-01-01.
    EXPECT_EQ(next_utc("@yearly", now_ms), 1798761600000);
    EXPECT_EQ(next_utc("0 0 13 * *", now_ms), 1797120000000);  // 2026-12-13.
    // Day of month and day of week both set: either one matches. 2026-12-11 is a Friday.
    EXPECT_EQ(next_utc("0 0 13 * FRI", now_ms), 1796947200000);
    EXPECT_EQ(next_utc("0 0 13 * 1-5/2", now_ms), 1796947200000);  // Monday, Wednesday, Friday.
    // The next run is after the time, also when the time is a run.
    EXPECT_EQ(next_utc("30 2 * * *", 1796956200000), 1796956200000 + 86400000);
}

/// Expressions that are not valid name the field.
TEST(CronSchedule, Invalid) {
    for (const char* text :
         {"", "* * * *", "* * * * * *", "60 * * * *", "* 24 * * *", "* * 0 * *", "* * * 13 *", "* * * * 8",
          "*/0 * * * *", "5-1 * * * *", "a * * * *", "1,,2 * * * *", "1- * * * *", "* * * * MONDAY", "@often"}) {
        auto parsed = parse_cron(text);
        EXPECT_FALSE(parsed.ok()) << text;
        if (!parsed.ok()) {
            EXPECT_EQ(parsed.error().code, ErrorCode::invalid_argument) << text;
        }
    }
    auto never = parse_cron("0 0 30 2 *");
    ASSERT_TRUE(never.ok());
    EXPECT_EQ(next_run_ms(never.value(), TimeZone::utc(), now_ms).error().code, ErrorCode::not_found);
}

/// A fixed offset moves the local time.
TEST(CronSchedule, FixedOffset) {
    auto zone = TimeZone::find("+02:00");
    ASSERT_TRUE(zone.ok());
    auto schedule = parse_cron("30 2 * * *");
    ASSERT_TRUE(schedule.ok());
    EXPECT_EQ(next_run_ms(schedule.value(), zone.value(), now_ms).value(), 1796949000000);  // 00:30Z.
    EXPECT_EQ(TimeZone::find("-05:30").value().offset_s(0), -19800);
    EXPECT_EQ(TimeZone::find("Not/AZone").error().code, ErrorCode::not_found);
    EXPECT_EQ(TimeZone::find("+15:00").error().code, ErrorCode::not_found);
}

/// When the clocks go forward, a time in the gap runs at the end of the gap. When they go back, a
/// time that occurs two times runs one time.
TEST(CronSchedule, DaylightSavingTime) {
    if (!dc::backup::has_time_zone_database()) {
        GTEST_SKIP() << "This build has no time zone database.";
    }
    auto london = TimeZone::find("Europe/London");
    ASSERT_TRUE(london.ok()) << london.error().message;
    auto schedule = parse_cron("30 1 * * *");
    ASSERT_TRUE(schedule.ok());
    const auto next = [&](s64 after) { return next_run_ms(schedule.value(), london.value(), after).value(); };
    // 2027-03-28: 01:00 GMT becomes 02:00 BST, so 01:30 does not exist. The run is at 01:00Z.
    EXPECT_EQ(next(1806148800000), 1806195600000);
    EXPECT_EQ(next(1806195600000), 1806280200000);  // 2027-03-29 01:30 BST = 00:30Z.
    // 2027-10-31: 02:00 BST becomes 01:00 GMT, so 01:30 occurs two times. The run is at the first.
    EXPECT_EQ(next(1824897600000), 1824942600000);  // 00:30Z.
    EXPECT_EQ(next(1824942600000), 1825032600000);  // 2027-11-01 01:30 GMT.
}

}  // namespace
