// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/app/wall_clock.hpp>

#include <gtest/gtest.h>

namespace {

using dc::s64;
using dc::app::duration_text;
using dc::app::WallClock;

constexpr s64 minute = 60'000;

/// Gives a time in minutes after 2026-12-25 19:00 UTC, a Friday.
constexpr s64 at(s64 minutes) noexcept {
    return 1'798'225'200'000 + minutes * minute;
}

/// Gives a clock with a fixed offset.
WallClock clock_at(const char* zone, bool hours_24 = true) {
    return WallClock(dc::TimeZone::find(zone).value(), hours_24);
}

/// Checks the two forms of a time, and the date.
TEST(WallClock, WritesTimes) {
    EXPECT_EQ(clock_at("UTC").time(at(0)), "19:00");
    EXPECT_EQ(clock_at("UTC", false).time(at(0)), "7:00 PM");
    EXPECT_EQ(clock_at("UTC", false).time(at(300)), "12:00 AM");
    EXPECT_EQ(clock_at("UTC", false).time(at(-420)), "12:00 PM");
    EXPECT_EQ(clock_at("UTC").time_with_seconds(at(0) + 7999), "19:00:07");
    EXPECT_EQ(clock_at("UTC", false).time_with_seconds(at(0)), "7:00:00 PM");
    EXPECT_EQ(clock_at("-05:00").time(at(0)), "14:00");
    EXPECT_EQ(clock_at("UTC").date(at(0)), "Fri 25 December");
    EXPECT_EQ(clock_at("+06:00").date(at(0)), "Sat 26 December");
}

/// Checks the texts that a person can type.
TEST(WallClock, ReadsTimes) {
    const WallClock c = clock_at("UTC");
    const s64 day = c.day(at(0));
    EXPECT_EQ(c.parse("22:30", day), at(210));
    EXPECT_EQ(c.parse(" 10:30 PM", day), at(210));
    EXPECT_EQ(c.parse("10:30p.m.", day), at(210));
    EXPECT_EQ(c.parse("22", day), at(180));
    EXPECT_EQ(c.parse("22:30:07", day), at(210) + 7000);
    EXPECT_EQ(c.parse("10:30:07 pm", day), at(210) + 7000);
    EXPECT_EQ(c.parse("12 am", day), at(-19 * 60));
    EXPECT_EQ(c.parse("12 pm", day), at(-7 * 60));
    for (const char* bad :
         {"", "x", "24:00", "22:60", "13 pm", "0 am", "22:", ":30", "-1", "1:2:3:4", "1:2:60", "222", "pm"}) {
        EXPECT_FALSE(c.parse(bad, day)) << bad;
    }
}

/// Checks that a time after midnight goes to the next date.
TEST(WallClock, FindsTheTimeAfterTheStart) {
    const WallClock c = clock_at("+02:00");
    EXPECT_EQ(c.parse_after("21:00", at(0)), at(0));
    EXPECT_EQ(c.parse_after("20:59", at(0)), at(24 * 60 - 1));
    EXPECT_EQ(c.parse_after("02:00", at(0)), at(300));
    EXPECT_FALSE(c.parse_after("late", at(0)));
}

/// Checks the next full hour, also in a zone with half hours.
TEST(WallClock, FindsTheNextHour) {
    EXPECT_EQ(clock_at("UTC").next_hour(at(0)), at(0));
    EXPECT_EQ(clock_at("UTC").next_hour(at(0) + 1), at(60));
    EXPECT_EQ(clock_at("+05:30").next_hour(at(0)), at(30));
}

/// Checks the lengths. They round up.
TEST(WallClock, WritesLengths) {
    EXPECT_EQ(duration_text(0), "less than 1 min");
    EXPECT_EQ(duration_text(minute), "1 min");
    EXPECT_EQ(duration_text(minute + 1), "2 min");
    EXPECT_EQ(duration_text(60 * minute), "1 h");
    EXPECT_EQ(duration_text(199 * minute), "3 h 19 min");
}

}  // namespace
