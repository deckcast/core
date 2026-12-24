// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/broadcast/segment_timer.hpp>

#include <gtest/gtest.h>

namespace dc::broadcast {
namespace {

/// Checks SegmentTimer: counts down and overruns.
TEST(SegmentTimer, CountsDownAndOverruns) {
    SegmentTimer t;
    EXPECT_FALSE(t.running());
    EXPECT_EQ(t.remaining_ms(5000), 0);
    t.start("Talk break", 120000, 1000);
    EXPECT_TRUE(t.running());
    EXPECT_EQ(t.label(), "Talk break");
    EXPECT_EQ(t.elapsed_ms(31000), 30000);
    EXPECT_EQ(t.remaining_ms(31000), 90000);
    EXPECT_FALSE(t.overrun(121000));
    EXPECT_TRUE(t.overrun(121001));
    EXPECT_EQ(t.remaining_ms(131000), -10000);
    t.stop();
    EXPECT_FALSE(t.overrun(131000));
}

/// Checks Clock: top of hour.
TEST(Clock, TopOfHour) {
    EXPECT_EQ(ms_to_top_of_hour(0), 3600000);
    EXPECT_EQ(ms_to_top_of_hour((14 * 60 + 58) * 60000LL), 2 * 60000);
    EXPECT_EQ(ms_to_top_of_hour(day_ms - 1), 1);
}

/// Checks Clock: formats.
TEST(Clock, Formats) {
    EXPECT_EQ(format_clock(((14 * 60 + 58) * 60 + 7) * 1000LL + 999), "14:58:07");
    EXPECT_EQ(format_clock(day_ms + 1000), "00:00:01");
}

/// Checks Clock: local time is in one day.
TEST(Clock, LocalTimeIsInOneDay) {
    const s64 ms = local_ms_of_day(std::chrono::system_clock::now());
    EXPECT_GE(ms, 0);
    EXPECT_LT(ms, day_ms);
}

}  // namespace
}  // namespace dc::broadcast
