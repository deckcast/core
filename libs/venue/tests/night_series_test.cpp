// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/venue/night_series.hpp>

#include "night_test_util.hpp"

#include <gtest/gtest.h>

#include <vector>

namespace {

using namespace dc::venue;
using dc::ErrorCode;
using dc::s64;
using dc::venue::test::at;
using dc::venue::test::evening;
using dc::venue::test::minute;

constexpr s64 day_ms = 86'400'000;

/// The day number of 2026-03-28, a Saturday.
constexpr s64 first_day = evening / day_ms;

/// Makes the calendar of the sample night, which starts at 20:00 UTC, and stops the test when that fails.
NightCalendar calendar(const char* zone, const char* rule, Night model = dc::venue::test::sample_night()) {
    auto made = NightCalendar::of({7, std::move(model), zone, rule});
    EXPECT_TRUE(made.ok()) << (made.ok() ? "" : made.error().message);
    return std::move(made).value();
}

/// Gives the days of planned nights.
std::vector<s64> days_of(const std::vector<PlannedNight>& nights) {
    std::vector<s64> days;
    for (const PlannedNight& p : nights) {
        days.push_back(p.day);
    }
    return days;
}

/// Checks a night each week, with the limits of the time span.
TEST(NightCalendar, GivesOneNightEachWeek) {
    const NightCalendar c = calendar("UTC", "FREQ=WEEKLY");
    const auto nights = c.between(evening, evening + 15 * day_ms);
    EXPECT_EQ(days_of(nights), (std::vector<s64>{first_day, first_day + 7, first_day + 14}));
    EXPECT_EQ(nights[1].series, 7);
    EXPECT_EQ(nights[1].night.id, 0);
    EXPECT_EQ(nights[1].night.title, "Friday Night");
    EXPECT_EQ(nights[1].night.starts_ms, evening + 7 * day_ms);
    EXPECT_EQ(nights[1].night.ends_ms, at(480) + 7 * day_ms);
}

/// Checks that a night that started before the time span is in the result until its end.
TEST(NightCalendar, GivesTheNightThatIsNotOver) {
    const NightCalendar c = calendar("UTC", "FREQ=WEEKLY");
    EXPECT_EQ(days_of(c.between(at(479), at(481))), (std::vector<s64>{first_day}));
    EXPECT_TRUE(c.between(at(480), at(481)).empty());
    EXPECT_TRUE(c.between(at(-60), at(0)).empty());
}

/// Checks the search for one date.
TEST(NightCalendar, FindsTheNightOfADate) {
    const NightCalendar c = calendar("UTC", "FREQ=WEEKLY;COUNT=2");
    ASSERT_TRUE(c.on(first_day + 7));
    EXPECT_EQ(c.on(first_day + 7)->night.starts_ms, evening + 7 * day_ms);
    EXPECT_FALSE(c.on(first_day + 1));
    EXPECT_FALSE(c.on(first_day - 7));
    EXPECT_FALSE(c.on(first_day + 14));
}

/// Checks that the date is the date on the clock of the venue: 20:00 UTC is the next morning in Auckland.
TEST(NightCalendar, UsesTheDateOfTheVenue) {
    const NightCalendar c = calendar("+13:00", "FREQ=WEEKLY;BYDAY=SU");
    EXPECT_EQ(c.day_of(evening), first_day + 1);
    EXPECT_EQ(days_of(c.between(evening, evening + 8 * day_ms)), (std::vector<s64>{first_day + 1, first_day + 8}));
}

/// Checks that each time stays on the clock when the clocks go forward.
TEST(NightCalendar, KeepsTheTimeOnTheClock) {
    if (!dc::has_time_zone_database()) {
        GTEST_SKIP() << "This build has no time zone database.";
    }
    Night model = dc::venue::test::sample_night();
    model.starts_ms -= 7 * day_ms;  // 2026-03-21, one week before the change.
    model.ends_ms -= 7 * day_ms;
    const NightCalendar c = calendar("Europe/London", "FREQ=WEEKLY", model);

    // The night of the change starts at 20:00 and ends at 04:00 on the clock, so it is one hour shorter.
    const auto change = c.on(first_day);
    ASSERT_TRUE(change);
    EXPECT_EQ(change->night.starts_ms, at(0));
    EXPECT_EQ(change->night.ends_ms, at(420));

    // One week later, 20:00 on the clock is 19:00 UTC.
    const auto later = c.on(first_day + 7);
    ASSERT_TRUE(later);
    EXPECT_EQ(later->night.starts_ms, at(-60) + 7 * day_ms);
}

/// Checks that a block in the hour that does not exist is left out, and that the blocks around it touch.
TEST(NightCalendar, LeavesOutABlockThatIsEmpty) {
    if (!dc::has_time_zone_database()) {
        GTEST_SKIP() << "This build has no time zone database.";
    }
    constexpr s64 week = 7 * day_ms / minute;
    NightPlan plan;
    plan.night = dc::venue::test::sample_night();
    plan.night.starts_ms -= 7 * day_ms;
    plan.night.ends_ms -= 7 * day_ms;
    plan.blocks = {dc::venue::test::block(1, "vox", 0 - week, 300 - week),
                   dc::venue::test::block(2, "floor", 300 - week, 360 - week),  // 01:00 to 02:00.
                   dc::venue::test::block(3, "vox", 360 - week, 480 - week)};
    const NightPlan copy = calendar("Europe/London", "FREQ=WEEKLY", plan.night).copy_to(first_day, plan);
    ASSERT_EQ(copy.blocks.size(), 2U);
    EXPECT_EQ(copy.blocks[0].ends_ms, at(300));
    EXPECT_EQ(copy.blocks[1].starts_ms, at(300));
    EXPECT_EQ(copy.blocks[1].ends_ms, at(420));
}

/// Checks that the copy starts new: no IDs, no handovers, and all the moments wait. The milliseconds stay.
TEST(NightCalendar, CopiesAPlanAsNew) {
    NightPlan plan;
    plan.night = dc::venue::test::sample_night();
    plan.blocks = {dc::venue::test::block(1, "vox", 0, 60, BlockKind::karaoke)};
    plan.moments = {dc::venue::test::moment(2, "vox", 30)};
    plan.moments[0].at_ms += 123;
    plan.moments[0].state = MomentState::done;
    plan.handovers.emplace_back();
    const NightPlan copy = calendar("UTC", "FREQ=WEEKLY").copy_to(first_day + 7, plan);
    ASSERT_EQ(copy.blocks.size(), 1U);
    EXPECT_EQ(copy.blocks[0].id, 0);
    EXPECT_EQ(copy.blocks[0].night, 0);
    EXPECT_EQ(copy.blocks[0].kind, BlockKind::karaoke);
    EXPECT_EQ(copy.blocks[0].starts_ms, at(0) + 7 * day_ms);
    ASSERT_EQ(copy.moments.size(), 1U);
    EXPECT_EQ(copy.moments[0].id, 0);
    EXPECT_EQ(copy.moments[0].at_ms, at(30) + 7 * day_ms + 123);
    EXPECT_EQ(copy.moments[0].state, MomentState::waiting);
    EXPECT_TRUE(copy.handovers.empty());
}

/// Checks the errors of the two texts.
TEST(NightCalendar, RefusesAnUnknownZoneOrRule) {
    const Night model = dc::venue::test::sample_night();
    EXPECT_EQ(NightCalendar::of({1, model, "Mars/Base", "FREQ=WEEKLY"}).error().code, ErrorCode::not_found);
    EXPECT_EQ(NightCalendar::of({1, model, "UTC", "each week"}).error().code, ErrorCode::invalid_argument);
}

}  // namespace
