// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/broadcast/day_summary.hpp>

#include "station.hpp"

#include <gtest/gtest.h>

#include <vector>

namespace {

using namespace dc::broadcast;
using namespace dc::broadcast::test;
using dc::s64;

/// Makes an entry with a planned time in minutes and a difference in seconds.
AsRunEntry entry(ItemKind kind, s64 planned, s64 late_s, AsRunState state = AsRunState::played) {
    AsRunEntry out;
    out.kind = kind;
    out.state = state;
    out.planned_ms = monday + planned * minute;
    out.starts_ms = out.planned_ms + late_s * 1000;
    out.ends_ms = out.starts_ms + minute;
    return out;
}

/// Checks each number of the summary.
TEST(DaySummary, CountsTheEntries) {
    AsRunEntry added = entry(ItemKind::jingle, 20, 0);
    added.planned_ms = 0;
    const std::vector<AsRunEntry> log = {entry(ItemKind::program, 0, 0),
                                         entry(ItemKind::song, 3, 6),
                                         entry(ItemKind::advert, 15, -24),
                                         added,
                                         entry(ItemKind::advert, 30, 0, AsRunState::failed),
                                         entry(ItemKind::song, 59, 7, AsRunState::cut),
                                         entry(ItemKind::program, 60, 2),
                                         entry(ItemKind::graphic, 60, 0)};
    std::vector<RundownItem> plan(3);
    plan[0].starts_ms = monday;
    plan[1].starts_ms = monday + hour;
    plan[2].starts_ms = monday + 2 * hour;
    for (RundownItem& item : plan) {
        item.start = StartMode::hard;
    }
    const DaySummary sum = summarize(log, plan, dc::TimeZone::utc());
    EXPECT_EQ(sum.aired, 7U);
    EXPECT_EQ(sum.not_planned, 1U);
    EXPECT_EQ(sum.not_aired, 1U);
    EXPECT_EQ(sum.adverts, 2U);
    EXPECT_EQ(sum.adverts_aired, 1U);
    EXPECT_EQ(sum.hard_starts, 2U);
    EXPECT_EQ(sum.hard_starts_on_time, 1U);
    ASSERT_EQ(sum.hours.size(), 2U);
    EXPECT_EQ(sum.hours[0].hour_ms, monday);
    EXPECT_EQ(sum.hours[0].drift_ms, -24'000);
    EXPECT_EQ(sum.hours[1].drift_ms, 2'000);
}

/// Checks which entries a person should look at.
TEST(DaySummary, FindsTheDifferences) {
    EXPECT_FALSE(differs(entry(ItemKind::song, 1, 1)));
    EXPECT_TRUE(differs(entry(ItemKind::song, 1, 2)));
    EXPECT_TRUE(differs(entry(ItemKind::song, 1, 0, AsRunState::skipped)));
    EXPECT_FALSE(difference_ms(entry(ItemKind::song, 1, 0, AsRunState::skipped)).has_value());
}

/// Checks a zone with half an hour: the hours are those on the wall.
TEST(DaySummary, UsesTheLocalHours) {
    const std::vector<AsRunEntry> log = {entry(ItemKind::song, 29, 3), entry(ItemKind::song, 31, 4)};
    const DaySummary sum = summarize(log, {}, dc::TimeZone::find("+05:30").value());
    ASSERT_EQ(sum.hours.size(), 2U);
    EXPECT_EQ(sum.hours[1].hour_ms, monday + 30 * minute);
}

}  // namespace
