// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/time_zone.hpp>

#include <deckcast/base/types.hpp>

#include <gtest/gtest.h>

#include <ctime>

namespace {

using dc::ErrorCode;
using dc::s64;
using dc::TimeZone;

/// UTC and the fixed offsets need no database.
TEST(TimeZone, FixedOffsets) {
    EXPECT_EQ(TimeZone::utc().to_utc_s(1000), 1000);
    EXPECT_EQ(TimeZone::find("Etc/UTC").value().offset_s(0), 0);
    const TimeZone east = TimeZone::find("+05:30").value();
    EXPECT_EQ(east.name(), "+05:30");
    EXPECT_EQ(east.to_local_s(0), 19'800);
    EXPECT_EQ(east.to_utc_s(19'800), 0);
    for (const char* name : {"", "+5", "+15:00", "+01:60", "No/Zone", "../etc/passwd"}) {
        EXPECT_EQ(TimeZone::find(name).error().code, ErrorCode::not_found) << name;
    }
}

/// The zone of this computer agrees with the C library, and find() accepts its name.
TEST(TimeZone, OfThisComputer) {
    const TimeZone local = TimeZone::local();
    const std::time_t now = std::time(nullptr);
    std::tm clock{};
#if defined(_WIN32)
    ASSERT_EQ(localtime_s(&clock, &now), 0);
#else
    ASSERT_NE(localtime_r(&now, &clock), nullptr);
#endif
    const s64 minutes = ((local.to_local_s(now) % 86'400) + 86'400) % 86'400 / 60;
    EXPECT_EQ(minutes, clock.tm_hour * 60 + clock.tm_min) << local.name();
    const auto again = TimeZone::find(local.name());
    ASSERT_TRUE(again.ok()) << local.name();
    EXPECT_EQ(again.value().offset_s(now), local.offset_s(now));
}

/// The zones of the database change the clocks to the north and to the south of the equator.
TEST(TimeZone, DaylightSavingTime) {
    if (!dc::has_time_zone_database()) {
        GTEST_SKIP() << "This build has no time zone database.";
    }
    const TimeZone london = TimeZone::find("Europe/London").value();
    // 2027-03-28 01:00 UTC: 01:00 GMT becomes 02:00 BST.
    constexpr s64 change = 1'806'195'600;
    EXPECT_EQ(london.offset_s(change - 1), 0);
    EXPECT_EQ(london.offset_s(change), 3600);
    EXPECT_EQ(london.to_utc_s(change - 1), change - 1);  // 00:59:59.
    EXPECT_EQ(london.to_utc_s(change), change);          // 01:00 does not exist.
    EXPECT_EQ(london.to_utc_s(change + 1800), change);   // 01:30 does not exist.
    EXPECT_EQ(london.to_utc_s(change + 3600), change);   // 02:00 BST.
    // 2027-10-31 01:00 UTC: 02:00 BST becomes 01:00 GMT. 01:30 occurs two times.
    constexpr s64 back = 1'824'944'400;
    EXPECT_EQ(london.to_utc_s(back + 1800), back - 1800);
    EXPECT_EQ(london.to_utc_s(back + 3600), back + 3600);  // 02:00 GMT.

    const TimeZone sydney = TimeZone::find("Australia/Sydney").value();
    EXPECT_EQ(sydney.offset_s(1'798'761'600), 39'600);  // 2027-01-01, in summer.
    EXPECT_EQ(sydney.offset_s(1'814'400'000), 36'000);  // 2027-07-01, in winter.
}

}  // namespace
