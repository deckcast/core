// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/base/civil.hpp>

#include <gtest/gtest.h>

namespace {

using namespace dc;  // NOLINT(google-build-using-namespace): short names in the tests.

/// Day 0 is 1970-01-01, a Thursday.
TEST(Civil, Epoch) {
    const civil::Civil c = civil::civil_of_day(0);
    EXPECT_EQ(c.year, 1970);
    EXPECT_EQ(c.month, 1);
    EXPECT_EQ(c.day, 1);
    EXPECT_EQ(c.weekday, 4);
    EXPECT_EQ(civil::day_of_civil(1970, 1, 1), 0);
}

/// Dates before 1970, leap days and the end of a century go both ways.
TEST(Civil, KnownDates) {
    EXPECT_EQ(civil::day_of_civil(2000, 2, 29), 11016);
    EXPECT_EQ(civil::day_of_civil(1904, 1, 1), -24107);
    EXPECT_EQ(civil::day_of_civil(1601, 1, 1), -134774);
    EXPECT_EQ(civil::iso_date(-1), "1969-12-31");
    EXPECT_EQ(civil::iso_date(11016), "2000-02-29");
    EXPECT_EQ(civil::iso_date(civil::day_of_civil(2100, 3, 1)), "2100-03-01");
}

/// Each day of 1600 to 2400 gives back its day number.
TEST(Civil, RoundTrip) {
    for (s64 day = civil::day_of_civil(1600, 1, 1); day < civil::day_of_civil(2400, 1, 1); ++day) {
        const civil::Civil c = civil::civil_of_day(day);
        ASSERT_EQ(civil::day_of_civil(c.year, c.month, c.day), day);
    }
}

/// A negative time is in the day before 1970-01-01, with a positive rest.
TEST(Civil, SplitSeconds) {
    EXPECT_EQ(civil::split_seconds(86399), (std::pair<s64, s64>{0, 86399}));
    EXPECT_EQ(civil::split_seconds(-1), (std::pair<s64, s64>{-1, 86399}));
    EXPECT_EQ(civil::split_seconds(-86400), (std::pair<s64, s64>{-1, 0}));
    EXPECT_EQ(civil::floor_div(-1, 1000), -1);
}

}  // namespace
