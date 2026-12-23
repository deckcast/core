// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/broadcast/schedule.hpp>

#include <deckcast/base/civil.hpp>
#include <deckcast/base/time_zone.hpp>
#include <deckcast/base/types.hpp>

#include <gtest/gtest.h>

#include <string>
#include <vector>

namespace {

using namespace dc::broadcast;
using dc::s64;
using dc::usize;

constexpr s64 hour = 3600;
constexpr s64 day = 24 * hour;

/// Gives a local time.
s64 local(int year, int month, int d, int h = 0, int minute = 0) {
    return dc::civil::day_of_civil(year, month, d) * day + h * hour + minute * 60;
}

/// Gives a channel in London with no shows.
ChannelPlan london() {
    ChannelPlan plan;
    plan.channel = {1, ChannelKind::radio, "FM", "Europe/London"};
    return plan;
}

/// Adds a show with one show time. The show and the show time have the same key.
void add(ChannelPlan& plan, s64 id, const char* title, s64 start, s64 length, const char* rule = "", int priority = 0) {
    plan.shows.push_back({id, 1, title, "Host", "", 0});
    plan.times.push_back({id, id, start, length, rule, priority});
}

/// Gives the events between two local times of the channel as "title start-end" with local times.
std::vector<std::string> events(const ChannelPlan& plan, s64 from, s64 to) {
    const auto zone = dc::TimeZone::find(plan.channel.time_zone);
    if (!zone.ok()) {
        ADD_FAILURE() << zone.error().message;
        return {};
    }
    auto found = plan.instances(zone.value().to_utc_s(from) * 1000, zone.value().to_utc_s(to) * 1000);
    if (!found.ok()) {
        ADD_FAILURE() << found.error().message;
        return {};
    }
    const auto text = [&](s64 ms) {
        const auto [d, s] = dc::civil::split_seconds(zone.value().to_local_s(ms / 1000));
        const auto two = [](s64 n) { return (n < 10 ? "0" : "") + std::to_string(n); };
        return dc::civil::iso_date(d).substr(8) + "/" + two(s / hour) + ":" + two(s / 60 % 60);
    };
    std::vector<std::string> out;
    for (const ShowInstance& i : found.value()) {
        out.push_back(i.title + " " + text(i.starts_ms) + "-" + text(i.ends_ms));
    }
    return out;
}

/// A test that needs the zones of the system.
class ZonedSchedule : public ::testing::Test {
protected:
    /// Skips the test in a build with no zones.
    void SetUp() override {
        if (!dc::has_time_zone_database()) {
            GTEST_SKIP() << "This build has no time zone database.";
        }
    }
};

/// A channel that is full each day has no gap and no overlap in the two weeks when the clocks change, and each show
/// starts at its time on the clock.
TEST_F(ZonedSchedule, FullWeekAcrossTheClockChanges) {
    ChannelPlan plan = london();
    add(plan, 1, "Night", local(2027, 1, 1, 0), 6 * hour, "FREQ=DAILY");
    add(plan, 2, "Breakfast", local(2027, 1, 1, 6), 4 * hour, "FREQ=WEEKLY;BYDAY=MO,TU,WE,TH,FR");
    add(plan, 3, "Weekend", local(2027, 1, 2, 6), 4 * hour, "FREQ=WEEKLY;BYDAY=SA,SU");
    add(plan, 4, "Day", local(2027, 1, 1, 10), 14 * hour, "FREQ=DAILY");
    const auto zone = dc::TimeZone::find("Europe/London").value();
    struct Week {
        s64 from;
        s64 hours;
    };
    for (const Week week :
         {Week{local(2027, 3, 22), 167}, Week{local(2027, 10, 25), 169}, Week{local(2027, 6, 7), 168}}) {
        const s64 from = zone.to_utc_s(week.from) * 1000;
        const s64 to = zone.to_utc_s(week.from + 7 * day) * 1000;
        EXPECT_EQ((to - from) / 1000, week.hours * hour);
        const auto found = plan.instances(from, to);
        ASSERT_TRUE(found.ok()) << found.error().message;
        EXPECT_EQ(found.value().size(), 21U);
        EXPECT_TRUE(find_problems(found.value(), from, to).empty());
        for (const ShowInstance& i : found.value()) {
            const s64 clock = zone.to_local_s(i.starts_ms / 1000);
            EXPECT_EQ(clock, i.original_local_s) << i.title;
        }
    }
    // The night show is 5 hours in spring and 7 hours in autumn.
    const auto spring =
        plan.instances(zone.to_utc_s(local(2027, 3, 28)) * 1000, zone.to_utc_s(local(2027, 3, 28, 5)) * 1000);
    ASSERT_EQ(spring.value().size(), 1U);
    EXPECT_EQ(spring.value()[0].ends_ms - spring.value()[0].starts_ms, 5 * hour * 1000);
    const auto autumn =
        plan.instances(zone.to_utc_s(local(2027, 10, 31)) * 1000, zone.to_utc_s(local(2027, 10, 31, 5)) * 1000);
    ASSERT_EQ(autumn.value().size(), 1U);
    EXPECT_EQ(autumn.value()[0].ends_ms - autumn.value()[0].starts_ms, 7 * hour * 1000);
}

/// Shows around the hour that does not exist: a show in the gap is gone, and its neighbours still meet.
TEST_F(ZonedSchedule, ShowInTheMissingHour) {
    ChannelPlan plan = london();
    add(plan, 1, "A", local(2027, 3, 27, 0), hour, "FREQ=DAILY");
    add(plan, 2, "B", local(2027, 3, 27, 1), hour, "FREQ=DAILY");
    add(plan, 3, "C", local(2027, 3, 27, 2), hour, "FREQ=DAILY");
    EXPECT_EQ(events(plan, local(2027, 3, 28), local(2027, 3, 28, 12)),
              (std::vector<std::string>{"A 28/00:00-28/02:00", "C 28/02:00-28/03:00"}));
    // In autumn, the show at the hour that occurs two times has the two hours.
    EXPECT_EQ(events(plan, local(2027, 10, 31), local(2027, 10, 31, 12)),
              (std::vector<std::string>{"A 31/00:00-31/01:00", "B 31/01:00-31/02:00", "C 31/02:00-31/03:00"}));
}

/// An event with no rule occurs one time. An event that started before the window is a part of it.
TEST(Schedule, WindowEdges) {
    ChannelPlan plan = london();
    plan.channel.time_zone = "UTC";
    add(plan, 1, "One", local(2027, 5, 1, 22), 4 * hour);
    add(plan, 2, "Long", local(2027, 4, 28, 0), max_show_s);
    EXPECT_EQ(events(plan, local(2027, 5, 2), local(2027, 5, 3)),
              (std::vector<std::string>{"Long 28/00:00-05/00:00", "One 01/22:00-02/02:00"}));
    EXPECT_EQ(events(plan, local(2027, 5, 2, 2), local(2027, 5, 3)).size(), 1U);  // The end is not a part.
    EXPECT_EQ(events(plan, local(2027, 4, 1), local(2027, 4, 28)).size(), 0U);    // The start of the next day.
    EXPECT_EQ(events(plan, local(2027, 5, 5), local(2027, 5, 9)).size(), 0U);
}

/// A change cancels, moves or renames one event, and the other events stay.
TEST(Schedule, Changes) {
    ChannelPlan plan = london();
    plan.channel.time_zone = "UTC";
    add(plan, 1, "Show", local(2027, 5, 3, 9), hour, "FREQ=DAILY;COUNT=5");
    plan.changes = {
        {11, 1, local(2027, 5, 4, 9), ShowChangeKind::cancelled, 0, 0, "", ""},
        {12, 1, local(2027, 5, 5, 9), ShowChangeKind::changed, local(2027, 5, 20, 12), 2 * hour, "Special", ""},
        {13, 1, local(2027, 5, 9, 9), ShowChangeKind::changed, local(2027, 5, 9, 10), hour, "Lost", ""}};
    EXPECT_EQ(events(plan, local(2027, 5, 1), local(2027, 6, 1)),
              (std::vector<std::string>{"Show 03/09:00-03/10:00", "Show 06/09:00-06/10:00", "Show 07/09:00-07/10:00",
                                        "Special 20/12:00-20/14:00"}));
    // The new time is in the window, and the old time is not.
    const auto moved = plan.instances(local(2027, 5, 20) * 1000, local(2027, 5, 21) * 1000);
    ASSERT_EQ(moved.value().size(), 1U);
    EXPECT_EQ(moved.value()[0].change, 12);
    EXPECT_EQ(moved.value()[0].original_local_s, local(2027, 5, 5, 9));
    EXPECT_EQ(moved.value()[0].host, "Host");  // The change has no host.
    EXPECT_EQ(plan.instances(local(2027, 5, 5) * 1000, local(2027, 5, 6) * 1000).value().size(), 0U);
    // The series has no event on 9 May.
    const auto lost = plan.lost_changes();
    ASSERT_EQ(lost.value().size(), 1U);
    EXPECT_EQ(lost.value()[0].id, 13);
}

/// A bad zone or rule gives an error, and not an empty schedule.
TEST(Schedule, Errors) {
    ChannelPlan plan = london();
    plan.channel.time_zone = "No/Zone";
    EXPECT_FALSE(plan.instances(0, 1000).ok());
    EXPECT_FALSE(plan.lost_changes().ok());
    plan.channel.time_zone = "UTC";
    add(plan, 1, "Show", 0, hour, "FREQ=NEVER");
    EXPECT_FALSE(plan.instances(0, 1000).ok());
}

/// The highest priority is on air, then the later start, then the higher key.
TEST(Schedule, OnAir) {
    std::vector<ShowInstance> all(4);
    all[0] = {1, 1, 0, 0, 0, 100, 0, "Day", ""};
    all[1] = {2, 2, 0, 0, 10, 50, 0, "Later", ""};
    all[2] = {3, 3, 0, 0, 10, 50, 0, "Higher key", ""};
    all[3] = {4, 4, 0, 0, 5, 30, 1, "Special", ""};
    EXPECT_EQ(on_air(all, 0)->title, "Day");
    EXPECT_EQ(on_air(all, 10)->title, "Special");
    EXPECT_EQ(on_air(all, 30)->title, "Higher key");
    EXPECT_EQ(on_air(all, 50)->title, "Day");
    EXPECT_EQ(on_air(all, 100), nullptr);
    EXPECT_EQ(on_air({}, 0), nullptr);
}

/// The gaps are at the start, between the shows and at the end. A higher priority covers a show without a problem.
TEST(Schedule, Problems) {
    std::vector<ShowInstance> all;
    const auto put = [&](s64 id, s64 from, s64 to, int priority = 0) {
        all.push_back({id, id, 0, 0, from, to, priority, "", ""});
    };
    put(1, -50, 5);
    put(2, 10, 40);
    put(3, 20, 25);
    put(4, 30, 50);
    put(5, 32, 35, 1);
    put(6, 60, 70);
    const auto found = find_problems(all, 0, 100);
    ASSERT_EQ(found.size(), 5U);
    const auto is = [&](usize n, ProblemKind kind, s64 from, s64 to, s64 first, s64 second) {
        EXPECT_EQ(found[n].kind, kind) << n;
        EXPECT_EQ(found[n].from_ms, from) << n;
        EXPECT_EQ(found[n].to_ms, to) << n;
        EXPECT_EQ(found[n].first, first) << n;
        EXPECT_EQ(found[n].second, second) << n;
    };
    is(0, ProblemKind::gap, 5, 10, 0, 0);
    is(1, ProblemKind::overlap, 20, 25, 2, 3);
    is(2, ProblemKind::overlap, 30, 40, 2, 4);
    is(3, ProblemKind::gap, 50, 60, 0, 0);
    is(4, ProblemKind::gap, 70, 100, 0, 0);
    EXPECT_EQ(find_problems({}, 0, 10).size(), 1U);
}

}  // namespace
