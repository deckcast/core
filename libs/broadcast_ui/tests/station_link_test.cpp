// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include "station_test.hpp"

#include <algorithm>
#include <string>

namespace {

using namespace dc::broadcast_ui;
using namespace dc::broadcast_ui::test;
using dc::ErrorCode;
using dc::s64;
using dc::usize;
using dc::broadcast::RundownItem;

/// The tests of the link use the page of the rundown, because it has no edits of its own at the start.
class StationLinkTest : public StationPageTest<RundownPage> {
protected:
    /// Makes the rundown of the day on the screen, and gives the error or an empty text.
    std::string make() {
        std::string error;
        window.page_link->make_rundown([&error](const dc::Error& e) { error = e.message; });
        window.settle();
        return error;
    }

    /// Changes the rundown, and gives the error or an empty text.
    std::string change(RundownChange fn) {
        std::string error;
        window.page_link->edit_rundown(std::move(fn), [&error](const dc::Error& e) { error = e.message; });
        window.settle();
        return error;
    }
};

/// Checks the first view: the first channel and the present day.
TEST_F(StationLinkTest, ShowsTheFirstChannelToday) {
    const StationView& view = window.page.view();
    EXPECT_EQ(view.plan.channel.id, channel);
    EXPECT_EQ(view.day, friday_day);
    EXPECT_EQ(view.from_ms, friday);
    EXPECT_EQ(view.to_ms, friday + 24 * hour);
    EXPECT_TRUE(view.rundown.empty());
}

/// Checks that the page follows the present day after midnight, but stays on a day that a person selected.
TEST_F(StationLinkTest, FollowsTheDay) {
    window.now = friday + 24 * hour + minute;
    window.tick();
    EXPECT_EQ(window.page.view().day, friday_day + 1);
    window.page_link->show_day(friday_day);
    window.settle();
    window.now += 24 * hour;
    window.tick();
    EXPECT_EQ(window.page.view().day, friday_day);
}

/// Checks that a rundown of the present day keeps the hours that have a plan.
TEST_F(StationLinkTest, MakesTheRestOfTheDay) {
    ASSERT_EQ(make(), "");
    const auto first = items();
    ASSERT_FALSE(first.empty());
    EXPECT_EQ(first.front().starts_ms, friday + 14 * hour);

    window.library = sample_library(60);
    ASSERT_EQ(make(), "");
    const auto remade = items();
    const auto change_at = std::ranges::mismatch(first, remade, {}, &RundownItem::title, &RundownItem::title);
    ASSERT_NE(change_at.in1, first.end());
    EXPECT_GE(change_at.in1->starts_ms, friday + 15 * hour);
    s64 free_ms = remade.front().starts_ms;
    for (const RundownItem& item : remade) {
        ASSERT_EQ(item.starts_ms, free_ms) << item.title;
        free_ms = item.ends_ms;
    }
}

/// Checks that a rundown ends where the rundown of the next day starts.
TEST_F(StationLinkTest, EndsAtTheNextDay) {
    window.page_link->show_day(friday_day + 1);
    ASSERT_EQ(make(), "");
    window.page_link->show_day(std::nullopt);
    ASSERT_EQ(make(), "");
    const auto next = other->log->rundown(channel, friday + 24 * hour, friday + 25 * hour).value();
    EXPECT_EQ(items().back().ends_ms, next.front().starts_ms);
}

/// Checks that a day that is over does not get a rundown.
TEST_F(StationLinkTest, KeepsAPastDay) {
    window.page_link->show_day(friday_day - 1);
    EXPECT_EQ(make(), "This day is over.");
}

/// Checks an edit: the items after it move, a song without time becomes a problem, and an error saves nothing.
TEST_F(StationLinkTest, EditsTheRundown) {
    save_items();
    const auto before = items();
    EXPECT_EQ(
        change([](std::vector<RundownItem>&) -> dc::Result<usize> { return dc::fail(ErrorCode::conflict, "No."); }),
        "No.");
    EXPECT_EQ(items(), before);

    EXPECT_EQ(change([](std::vector<RundownItem>& all) -> dc::Result<usize> {
                  RundownItem live;
                  live.kind = dc::broadcast::ItemKind::live;
                  live.title = "Guest";
                  live.ends_ms = 6 * minute;
                  all.insert(all.begin() + 1, live);
                  return usize{1};
              }),
              "");
    const auto after = items();
    EXPECT_EQ(after[1].title, "Guest");
    EXPECT_EQ(after[2].title, "A");
    EXPECT_EQ(after[3].title, "C") << "B has no time before the hard start.";
    ASSERT_EQ(window.page.view().problems.size(), 1U);
    EXPECT_EQ(window.page.view().problems[0].detail, "B");
}

/// Checks that a removed channel does not stay on the screen.
TEST_F(StationLinkTest, LeavesARemovedChannel) {
    const auto television = add_channel(*other->plans, dc::broadcast::ChannelKind::tv, {25, 1});
    window.page_link->show_channel(television);
    window.settle();
    EXPECT_EQ(window.page.view().plan.channel.id, television);
    ASSERT_TRUE(other->plans->remove(dc::broadcast::PlanPart::channel, television).ok());
    window.tick();
    EXPECT_EQ(window.page.view().plan.channel.id, channel);
}

}  // namespace
