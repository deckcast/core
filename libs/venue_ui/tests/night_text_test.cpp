// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/venue_ui/night_text.hpp>

#include "sample_night.hpp"

#include <gtest/gtest.h>

namespace {

using namespace dc::venue_ui;
using dc::s64;
using dc::venue::NightBlock;
using dc::venue::NightPlan;
using dc::venue_ui::test::at;
using dc::venue_ui::test::minute;

/// Gives a clock with a fixed offset.
VenueClock clock_at(const char* zone, bool hours_24 = true) {
    return VenueClock(dc::TimeZone::find(zone).value(), hours_24);
}

/// Checks the two forms of a time, and the date.
TEST(VenueClock, WritesTimes) {
    EXPECT_EQ(clock_at("UTC").time(at(0)), "19:00");
    EXPECT_EQ(clock_at("UTC", false).time(at(0)), "7:00 PM");
    EXPECT_EQ(clock_at("UTC", false).time(at(300)), "12:00 AM");
    EXPECT_EQ(clock_at("UTC", false).time(at(-420)), "12:00 PM");
    EXPECT_EQ(clock_at("-05:00").time(at(0)), "14:00");
    EXPECT_EQ(clock_at("UTC").date(at(0)), "Fri 25 December");
    EXPECT_EQ(clock_at("+06:00").date(at(0)), "Sat 26 December");
}

/// Checks the texts that a person can type.
TEST(VenueClock, ReadsTimes) {
    const VenueClock c = clock_at("UTC");
    const s64 day = c.day(at(0));
    EXPECT_EQ(c.parse("22:30", day), at(210));
    EXPECT_EQ(c.parse(" 10:30 PM", day), at(210));
    EXPECT_EQ(c.parse("10:30p.m.", day), at(210));
    EXPECT_EQ(c.parse("22", day), at(180));
    EXPECT_EQ(c.parse("12 am", day), at(-19 * 60));
    EXPECT_EQ(c.parse("12 pm", day), at(-7 * 60));
    for (const char* bad : {"", "x", "24:00", "22:60", "13 pm", "0 am", "22:", ":30", "-1", "1:2:3", "222", "pm"}) {
        EXPECT_FALSE(c.parse(bad, day)) << bad;
    }
}

/// Checks that a time after midnight goes to the next date.
TEST(VenueClock, FindsTheTimeAfterTheStart) {
    const VenueClock c = clock_at("+02:00");
    EXPECT_EQ(c.parse_after("21:00", at(0)), at(0));
    EXPECT_EQ(c.parse_after("20:59", at(0)), at(24 * 60 - 1));
    EXPECT_EQ(c.parse_after("02:00", at(0)), at(300));
    EXPECT_FALSE(c.parse_after("late", at(0)));
}

/// Checks the next full hour, also in a zone with half hours.
TEST(VenueClock, FindsTheNextHour) {
    EXPECT_EQ(clock_at("UTC").next_hour(at(0)), at(0));
    EXPECT_EQ(clock_at("UTC").next_hour(at(0) + 1), at(60));
    EXPECT_EQ(clock_at("+05:30").next_hour(at(0)), at(30));
}

/// Checks the lengths. They round up.
TEST(NightText, WritesLengths) {
    EXPECT_EQ(duration_text(0), "less than 1 min");
    EXPECT_EQ(duration_text(minute), "1 min");
    EXPECT_EQ(duration_text(minute + 1), "2 min");
    EXPECT_EQ(duration_text(60 * minute), "1 h");
    EXPECT_EQ(duration_text(199 * minute), "3 h 19 min");
}

/// Checks the names of programs and blocks.
TEST(NightText, GivesNames) {
    EXPECT_EQ(program_name("vox"), "Vox");
    EXPECT_EQ(program_name(""), "Any program");
    NightBlock block;
    block.kind = dc::venue::BlockKind::dj_set;
    EXPECT_EQ(title_of(block), "DJ set");
    block.title = "Late set";
    EXPECT_EQ(title_of(block), "Late set");
}

/// Gives a night of Vox, then Floor.
NightPlan two_blocks() {
    NightPlan plan;
    plan.night = {1, "Night", "", at(0), at(480)};
    plan.blocks = {{1, 1, dc::venue::BlockKind::karaoke, "vox", "", "", at(0), at(240)},
                   {2, 1, dc::venue::BlockKind::dj_set, "floor", "", "", at(240), at(480)}};
    return plan;
}

/// Checks the sentence before the night, during it, when it is late, and after it.
TEST(NightText, TellsTheStatus) {
    NightPlan plan = two_blocks();
    const VenueClock c = clock_at("UTC");
    EXPECT_EQ(status_text(plan, at(-10), c), "The night starts on Fri 25 December at 19:00.");
    EXPECT_EQ(status_text(plan, at(192), c), "On time. DJ set starts in 48 min.");
    EXPECT_EQ(status_text(plan, at(252), c), "12 min late. DJ set waits.");
    plan.handovers = {{1, 1, 1, 2, {}, 0, "", dc::venue::HandoverState::done, at(240)}};
    EXPECT_EQ(status_text(plan, at(281), c), "On time. DJ set ends in 3 h 19 min.");
    EXPECT_EQ(status_text(plan, at(481), c), "The night is over.");
}

/// Checks the sentence of each kind of problem.
TEST(NightText, TellsTheProblem) {
    const VenueClock c = clock_at("UTC");
    NightPlan plan = two_blocks();
    EXPECT_EQ(problem_text(plan, c), "");
    plan.blocks[1].starts_ms = at(230);
    EXPECT_EQ(problem_text(plan, c), "DJ set starts 10 min before the block before it ends.");
    plan.blocks[1].starts_ms = at(250);
    EXPECT_EQ(problem_text(plan, c), "Nothing is planned for 10 min before DJ set.");
    plan = two_blocks();
    plan.blocks[1].ends_ms = at(500);
    EXPECT_EQ(problem_text(plan, c), "20 min of DJ set is outside the night.");
    plan = two_blocks();
    plan.blocks[1].ends_ms = plan.blocks[1].starts_ms;
    EXPECT_EQ(problem_text(plan, c), "DJ set has no length.");
    plan = two_blocks();
    plan.moments = {{5, 1, {}, "", "", at(500), {}}};
    EXPECT_EQ(problem_text(plan, c), "The moment at 03:20 is outside the night.");
}

}  // namespace
