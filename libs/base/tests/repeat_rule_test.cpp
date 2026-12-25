// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/repeat_rule.hpp>

#include <deckcast/base/civil.hpp>
#include <deckcast/base/types.hpp>

#include <gtest/gtest.h>

#include <limits>
#include <string>
#include <vector>

namespace {

using dc::ErrorCode;
using dc::parse_repeat_rule;
using dc::repeat_times;
using dc::s64;
using dc::TimeZone;

/// Gives a local time at 09:00.
s64 at9(s64 year, int month, int day) {
    return dc::civil::day_of_civil(year, month, day) * 86'400 + 9 * 3600;
}

/// Gives the dates of the events of a rule that starts at first, up to the end of a year, with a space between them.
std::string dates(const std::string& text, s64 first, s64 last_year) {
    auto rule = parse_repeat_rule(text);
    EXPECT_TRUE(rule.ok()) << text << ": " << (rule.ok() ? "" : rule.error().message);
    if (!rule.ok()) {
        return {};
    }
    std::string out;
    for (const s64 t : repeat_times(rule.value(), first, TimeZone::utc(), first, at9(last_year + 1, 1, 1))) {
        EXPECT_EQ(t - dc::civil::floor_div(t, 86'400) * 86'400, 9 * 3600);
        out += (out.empty() ? "" : " ") + dc::civil::iso_date(dc::civil::floor_div(t, 86'400));
    }
    return out;
}

/// The examples of RFC 5545, section 3.8.5.3, with the start on 2 September 1997 at 09:00.
TEST(RepeatRule, RfcExamples) {
    const s64 start = at9(1997, 9, 2);  // A Tuesday.
    EXPECT_EQ(dates("FREQ=DAILY;INTERVAL=10;COUNT=5", start, 1997),
              "1997-09-02 1997-09-12 1997-09-22 1997-10-02 1997-10-12");
    EXPECT_EQ(dates("FREQ=WEEKLY;COUNT=3", start, 1997), "1997-09-02 1997-09-09 1997-09-16");
    EXPECT_EQ(dates("FREQ=WEEKLY;INTERVAL=2;COUNT=8;WKST=SU;BYDAY=TU,TH", start, 1997),
              "1997-09-02 1997-09-04 1997-09-16 1997-09-18 1997-09-30 1997-10-02 1997-10-14 1997-10-16");
    EXPECT_EQ(dates("FREQ=MONTHLY;COUNT=4;BYDAY=1FR", at9(1997, 9, 5), 1998),
              "1997-09-05 1997-10-03 1997-11-07 1997-12-05");
    EXPECT_EQ(dates("FREQ=MONTHLY;INTERVAL=2;COUNT=4;BYDAY=1SU,-1SU", at9(1997, 9, 7), 1998),
              "1997-09-07 1997-09-28 1997-11-02 1997-11-30");
    EXPECT_EQ(dates("FREQ=MONTHLY;BYMONTHDAY=-3;COUNT=3", at9(1997, 9, 28), 1998), "1997-09-28 1997-10-29 1997-11-28");
    EXPECT_EQ(dates("FREQ=MONTHLY;COUNT=5;BYMONTHDAY=1,-1", at9(1997, 9, 30), 1998),
              "1997-09-30 1997-10-01 1997-10-31 1997-11-01 1997-11-30");
    EXPECT_EQ(dates("FREQ=YEARLY;COUNT=4;BYMONTH=6,7", at9(1997, 6, 10), 1999),
              "1997-06-10 1997-07-10 1998-06-10 1998-07-10");
    EXPECT_EQ(dates("FREQ=YEARLY;BYDAY=20MO;COUNT=3", at9(1997, 5, 19), 2000), "1997-05-19 1998-05-18 1999-05-17");
    // Friday the 13th, and the day of the elections in the USA.
    EXPECT_EQ(dates("FREQ=MONTHLY;BYDAY=FR;BYMONTHDAY=13;COUNT=3", start, 1999), "1998-02-13 1998-03-13 1998-11-13");
    EXPECT_EQ(dates("FREQ=YEARLY;INTERVAL=4;BYMONTH=11;BYDAY=TU;BYMONTHDAY=2,3,4,5,6,7,8", at9(1996, 11, 5), 2004),
              "1996-11-05 2000-11-07 2004-11-02");
    // The last work day of the month, and the third of Tuesday, Wednesday and Thursday.
    EXPECT_EQ(dates("FREQ=MONTHLY;BYDAY=MO,TU,WE,TH,FR;BYSETPOS=-2;COUNT=3", at9(1997, 9, 29), 1998),
              "1997-09-29 1997-10-30 1997-11-27");
    EXPECT_EQ(dates("FREQ=MONTHLY;COUNT=3;BYDAY=TU,WE,TH;BYSETPOS=3", at9(1997, 9, 4), 1998),
              "1997-09-04 1997-10-07 1997-11-06");
    // The start of the week changes the weeks of a rule with an interval.
    EXPECT_EQ(dates("FREQ=WEEKLY;INTERVAL=2;COUNT=4;BYDAY=TU,SU;WKST=MO", at9(1997, 8, 5), 1997),
              "1997-08-05 1997-08-10 1997-08-19 1997-08-24");
    EXPECT_EQ(dates("FREQ=WEEKLY;INTERVAL=2;COUNT=4;BYDAY=TU,SU;WKST=SU", at9(1997, 8, 5), 1997),
              "1997-08-05 1997-08-17 1997-08-19 1997-08-31");
}

/// A month or a year that does not have the day has no event.
TEST(RepeatRule, MissingDays) {
    EXPECT_EQ(dates("FREQ=MONTHLY", at9(2027, 1, 31), 2027),
              "2027-01-31 2027-03-31 2027-05-31 2027-07-31 2027-08-31 2027-10-31 2027-12-31");
    EXPECT_EQ(dates("FREQ=YEARLY", at9(2024, 2, 29), 2032), "2024-02-29 2028-02-29 2032-02-29");
    EXPECT_EQ(dates("FREQ=DAILY;BYMONTH=2;BYMONTHDAY=-1", at9(2027, 1, 1), 2028), "2027-02-28 2028-02-29");
}

/// UNTIL is part of the series. A UTC time uses the zone.
TEST(RepeatRule, Until) {
    EXPECT_EQ(dates("FREQ=DAILY;UNTIL=20270103", at9(2027, 1, 1), 2027), "2027-01-01 2027-01-02 2027-01-03");
    EXPECT_EQ(dates("FREQ=DAILY;UNTIL=20270103T085959", at9(2027, 1, 1), 2027), "2027-01-01 2027-01-02");
    EXPECT_EQ(dates("FREQ=DAILY;UNTIL=20270103T090000Z", at9(2027, 1, 1), 2027), "2027-01-01 2027-01-02 2027-01-03");
    const auto rule = parse_repeat_rule("FREQ=DAILY;UNTIL=20270102T140000Z").value();
    const TimeZone west = TimeZone::find("-05:00").value();
    EXPECT_EQ(repeat_times(rule, at9(2027, 1, 1), west, 0, at9(2028, 1, 1)).size(), 2U);
    const TimeZone more_west = TimeZone::find("-06:00").value();
    EXPECT_EQ(repeat_times(rule, at9(2027, 1, 1), more_west, 0, at9(2028, 1, 1)).size(), 1U);
}

/// Each window of a series gives the same events as the full series, also far from its start.
TEST(RepeatRule, WindowsAgreeWithTheSeries) {
    const s64 first = at9(2020, 2, 29);
    for (const char* text :
         {"FREQ=DAILY;INTERVAL=3", "FREQ=DAILY;BYDAY=MO,FR", "FREQ=WEEKLY;INTERVAL=2;BYDAY=SU,MO,SA",
          "FREQ=WEEKLY;INTERVAL=3;WKST=SA", "FREQ=MONTHLY;INTERVAL=5;BYDAY=-1SA", "FREQ=MONTHLY;BYMONTHDAY=31,1",
          "FREQ=YEARLY;INTERVAL=2;BYMONTH=1,12;BYDAY=MO", "FREQ=YEARLY;BYDAY=-1SU", "FREQ=DAILY;COUNT=2000",
          "FREQ=MONTHLY;BYDAY=MO,TU;BYSETPOS=-1,2"}) {
        const auto rule = parse_repeat_rule(text).value();
        const auto all = repeat_times(rule, first, TimeZone::utc(), first, at9(2030, 1, 1));
        ASSERT_FALSE(all.empty()) << text;
        std::vector<s64> joined;
        for (s64 from = first - 5 * 86'400; from < at9(2030, 1, 1); from += 11 * 86'400 + 7) {
            const s64 to = std::min(from + 11 * 86'400 + 7, at9(2030, 1, 1));
            const auto part = repeat_times(rule, first, TimeZone::utc(), from, to);
            joined.insert(joined.end(), part.begin(), part.end());
        }
        EXPECT_EQ(joined, all) << text;
    }
}

/// A rule that can never occur ends its search at the end of the window.
TEST(RepeatRule, NeverAndEmptyWindows) {
    const auto never = parse_repeat_rule("FREQ=YEARLY;BYMONTH=2;BYMONTHDAY=30").value();
    EXPECT_TRUE(repeat_times(never, at9(2027, 1, 1), TimeZone::utc(), 0, at9(2100, 1, 1)).empty());
    const dc::RepeatRule daily;
    EXPECT_TRUE(repeat_times(daily, 1000, TimeZone::utc(), 500, 1000).empty());
    EXPECT_TRUE(repeat_times(daily, 0, TimeZone::utc(), 10, 5).empty());
    // The first event is at from_s, and the one at to_s is out.
    EXPECT_EQ(repeat_times(daily, 0, TimeZone::utc(), 86'400, 2 * 86'400), std::vector<s64>{86'400});
    // Before 1970.
    EXPECT_EQ(repeat_times(daily, -86'400 * 3, TimeZone::utc(), -86'400 * 2, -86'400), std::vector<s64>{-86'400 * 2});
}

/// The text of a rule gives the same rule.
TEST(RepeatRule, RoundTrip) {
    for (const char* text :
         {"FREQ=DAILY", "FREQ=WEEKLY;INTERVAL=2;BYDAY=MO,WE,FR;WKST=SU", "FREQ=MONTHLY;COUNT=10;BYDAY=2TU,-1SU",
          "FREQ=YEARLY;UNTIL=20301231T235959Z;BYMONTH=1,12;BYMONTHDAY=-1,15",
          "FREQ=MONTHLY;UNTIL=20270102T030405;BYDAY=MO;BYSETPOS=1,-1"}) {
        auto rule = parse_repeat_rule(text);
        ASSERT_TRUE(rule.ok()) << text;
        EXPECT_EQ(to_text(rule.value()), text);
    }
    EXPECT_EQ(to_text(parse_repeat_rule(" rrule:freq=daily;until=20270103 ").value()),
              "FREQ=DAILY;UNTIL=20270103T235959");
}

/// Rules that are not valid give an error and not a different rule.
TEST(RepeatRule, Invalid) {
    for (const char* text : {"",
                             "DAILY",
                             "FREQ=",
                             "FREQ=SOMETIMES",
                             "INTERVAL=2",
                             "FREQ=DAILY;FREQ=DAILY",
                             "FREQ=DAILY;;COUNT=1",
                             "FREQ=DAILY;INTERVAL=0",
                             "FREQ=DAILY;INTERVAL=99999999999",
                             "FREQ=DAILY;COUNT=0",
                             "FREQ=DAILY;COUNT=-1",
                             "FREQ=DAILY;COUNT=1;UNTIL=20270101",
                             "FREQ=DAILY;UNTIL=20270229",
                             "FREQ=DAILY;UNTIL=2027-1-1",
                             "FREQ=DAILY;UNTIL=20270101T250000",
                             "FREQ=DAILY;UNTIL=20270101Z",
                             "FREQ=DAILY;BYMONTH=13",
                             "FREQ=DAILY;BYMONTH=1,",
                             "FREQ=MONTHLY;BYMONTHDAY=0",
                             "FREQ=MONTHLY;BYMONTHDAY=32",
                             "FREQ=WEEKLY;BYDAY=XX",
                             "FREQ=WEEKLY;BYDAY=1MO",
                             "FREQ=MONTHLY;BYDAY=0MO",
                             "FREQ=MONTHLY;BYDAY=+-1MO",
                             "FREQ=WEEKLY;BYMONTHDAY=1",
                             "FREQ=DAILY;BYSETPOS=1",
                             "FREQ=DAILY;WKST=1",
                             "FREQ=DAILY;X-PART=1"}) {
        auto rule = parse_repeat_rule(text);
        ASSERT_FALSE(rule.ok()) << text;
        EXPECT_EQ(rule.error().code, ErrorCode::invalid_argument) << text;
    }
    for (const char* text :
         {"FREQ=HOURLY", "FREQ=DAILY;BYHOUR=9", "FREQ=YEARLY;BYWEEKNO=20", "FREQ=YEARLY;BYYEARDAY=1"}) {
        EXPECT_EQ(parse_repeat_rule(text).error().code, ErrorCode::unsupported) << text;
    }
}

/// Checks the rule for the same weekday of each month: 2026-12-08 is the second Tuesday, and 2026-12-31 the fifth
/// Thursday.
TEST(RepeatRule, SameWeekdayOfEachMonth) {
    EXPECT_EQ(to_text(dc::monthly_weekday_rule(dc::civil::day_of_civil(2026, 12, 8))), "FREQ=MONTHLY;BYDAY=2TU");
    EXPECT_EQ(to_text(dc::monthly_weekday_rule(dc::civil::day_of_civil(2026, 12, 31))), "FREQ=MONTHLY;BYDAY=-1TH");
}

}  // namespace
