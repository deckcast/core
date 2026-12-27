// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/venue_ui/night_link.hpp>

#include "db_test_util.hpp"
#include "sample_night.hpp"

#include <gtest/gtest.h>

#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace dc::venue_ui;
using dc::ErrorCode;
using dc::Result;
using dc::s64;
using dc::venue::NightId;
using dc::venue::NightStore;
using dc::venue_ui::test::at;

/// A link of Vox, and a second store of Floor on the same database.
class NightLinkTest : public testing::Test {
protected:
    /// Opens the two stores.
    NightLinkTest() {
        dc::db::Config config;
        config.file = file_.path();
        floor = std::move(NightStore::open(config, "floor")).value();
        link = std::make_unique<NightLink>(std::move(NightStore::open(config, "vox")).value(), queue.post(),
                                           [this] { return now; });
        link->on_view([this](const NightView& v) { views.push_back(v); });
        link->on_error([this](const dc::Error& e) { errors.push_back(e.code); });
        link->on_connection([this](const std::string& text) { connection.push_back(text); });
    }

    /// Looks for changes and waits for the answer.
    void poll() {
        link->poll();
        queue.settle(*link);
    }

private:
    dc::db::test::TempDatabase file_{"venue_ui"};

protected:
    s64 now{at(100)};
    dc::app::test::PostQueue queue;
    std::unique_ptr<NightStore> floor;
    std::vector<NightView> views;
    std::vector<ErrorCode> errors;
    std::vector<std::string> connection;
    std::unique_ptr<NightLink> link;
};

/// Checks that an empty database gives a view with no night.
TEST_F(NightLinkTest, GivesAnEmptyView) {
    poll();
    ASSERT_EQ(views.size(), 1U);
    EXPECT_EQ(views[0].plan.night.id, 0);
    EXPECT_TRUE(views[0].choices.empty());
    EXPECT_TRUE(connection.empty());
}

/// Checks that a change of a different program gives one new view, and that no change gives none.
TEST_F(NightLinkTest, ShowsTheChangesOfADifferentProgram) {
    const NightId night = dc::venue_ui::test::add_sample(*floor);
    poll();
    ASSERT_EQ(views.size(), 1U);
    EXPECT_EQ(views[0].plan.night.id, night);
    EXPECT_EQ(views[0].plan.blocks.size(), 4U);
    poll();
    EXPECT_EQ(views.size(), 1U);
    ASSERT_TRUE(floor->remove_moment(night, views[0].plan.moments[0].id).ok());
    poll();
    ASSERT_EQ(views.size(), 2U);
    EXPECT_EQ(views[1].plan.moments.size(), 2U);
}

/// Checks that the edits run in order, and that an error comes to the page.
TEST_F(NightLinkTest, DoesTheEditsInOrder) {
    dc::venue_ui::test::add_sample(*floor);
    std::vector<int> order;
    for (int i = 0; i < 3; ++i) {
        link->edit([&order, i](NightStore&, NightId night) -> Result<NightId> {
            order.push_back(i);
            return i == 1 ? Result<NightId>{dc::fail(ErrorCode::conflict, "Test")} : Result<NightId>{night};
        });
    }
    queue.settle(*link);
    EXPECT_EQ(order, (std::vector<int>{0, 1, 2}));
    EXPECT_EQ(errors, (std::vector<ErrorCode>{ErrorCode::conflict}));
    EXPECT_EQ(views.size(), 3U);
}

/// Checks that the night for the guests starts one hour before the doors, and does not follow the screen.
TEST_F(NightLinkTest, GivesTheNightForTheGuests) {
    const NightId today = floor->add_night({0, "Today", "", at(200), at(400)}).value();
    const NightId later = floor->add_night({0, "Later", "", at(5000), at(5400)}).value();
    poll();
    EXPECT_EQ(views.back().tonight(at(139)), nullptr);
    ASSERT_NE(views.back().tonight(at(140)), nullptr);
    EXPECT_EQ(views.back().tonight(at(399))->id, today);
    EXPECT_EQ(views.back().tonight(at(400)), nullptr);
    link->show({later, 0, 0, "", 0});
    queue.settle(*link);
    EXPECT_EQ(views.back().plan.night.id, later);
    EXPECT_EQ(views.back().tonight(at(200))->id, today);
}

/// Checks that a planned night of a series is made one hour before its start, and only one time.
TEST_F(NightLinkTest, MakesTheNightOfToday) {
    const NightId model = dc::venue_ui::test::add_sample(*floor);
    ASSERT_TRUE(floor->add_series(model, "UTC", "FREQ=WEEKLY").ok());
    constexpr s64 week = 7 * 24 * 60;
    now = at(week - 61);
    poll();
    ASSERT_FALSE(views.empty());
    EXPECT_EQ(views.back().tonight(at(week)), nullptr);
    now = at(week - 60);
    link->edit([](NightStore&, NightId night) { return Result<NightId>{night}; });
    queue.settle(*link);
    ASSERT_NE(views.back().tonight(now), nullptr);
    EXPECT_EQ(views.back().tonight(now)->starts_ms, at(week));
    EXPECT_EQ(floor->nights(at(week), at(week + 1)).value().size(), 1U);
    link->edit([](NightStore&, NightId night) { return Result<NightId>{night}; });
    queue.settle(*link);
    EXPECT_EQ(floor->nights(at(week), at(week + 1)).value().size(), 1U);
}

/// Checks that a planned night of a series is made when a person selects it.
TEST_F(NightLinkTest, MakesAPlannedNight) {
    const NightId night = dc::venue_ui::test::add_sample(*floor);
    ASSERT_TRUE(floor->add_series(night, "UTC", "FREQ=WEEKLY").ok());
    poll();
    ASSERT_GE(views.back().choices.size(), 3U);
    EXPECT_EQ(views.back().choices[0].night, night);
    const NightChoice next = views.back().choices[1];
    EXPECT_EQ(next.night, 0);
    link->show(next);
    queue.settle(*link);
    EXPECT_NE(views.back().plan.night.id, night);
    EXPECT_EQ(views.back().plan.night.starts_ms, next.starts_ms);
    EXPECT_EQ(views.back().choices[1].night, views.back().plan.night.id);
}

/// Checks that the next night shows when a person removes the night on the screen.
TEST_F(NightLinkTest, LeavesARemovedNight) {
    const NightId night = dc::venue_ui::test::add_sample(*floor);
    poll();
    ASSERT_TRUE(floor->remove_night(night).ok());
    poll();
    EXPECT_EQ(views.back().plan.night.id, 0);
}

/// Checks that a lost database shows one time, and that the link finds it again.
TEST_F(NightLinkTest, TellsALostConnection) {
    dc::venue_ui::test::add_sample(*floor);
    poll();
    ASSERT_TRUE(floor->connection().execute("ALTER TABLE dc_change RENAME TO dc_away").ok());
    poll();
    poll();
    ASSERT_EQ(connection.size(), 1U);
    EXPECT_FALSE(connection[0].empty());
    ASSERT_TRUE(floor->connection().execute("ALTER TABLE dc_away RENAME TO dc_change").ok());
    poll();
    ASSERT_EQ(connection.size(), 2U);
    EXPECT_TRUE(connection[1].empty());
}

/// Checks that a posted answer does nothing after the link is destroyed.
TEST_F(NightLinkTest, CanStopWithWork) {
    link->poll();
    link->wait_for_worker();
    link.reset();
    queue.run();
    EXPECT_TRUE(views.empty());
}

}  // namespace
