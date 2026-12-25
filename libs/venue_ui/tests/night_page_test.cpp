// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/venue_ui/night_page.hpp>

#include "db_test_util.hpp"
#include "sample_night.hpp"
#include "test_util.hpp"

#include <gtest/gtest.h>

#include <memory>
#include <string>
#include <utility>

namespace {

using namespace dc::venue_ui;
using dc::s64;
using dc::venue::HandoverEvent;
using dc::venue::HandoverState;
using dc::venue::NightId;
using dc::venue::NightPlan;
using dc::venue::NightStore;
using dc::venue_ui::test::at;
using dc::venue_ui::test::PageWindow;
using Action = HandoverStatus::Action;
namespace ui = dc::ui;

/// The page of Vox and the page of Floor on the same database.
class NightPageTest : public testing::Test {
protected:
    /// Makes the sample night.
    NightPageTest() {
        config_.file = file_.path();
        store = std::move(NightStore::open(config_, "test")).value();
        night = test::add_sample(*store);
    }

    /// Opens the page of a program, at a time in minutes after the doors open.
    std::unique_ptr<PageWindow> open(const char* app, s64 minutes) {
        auto window = std::make_unique<PageWindow>(app, config_, minutes, ui::test::floor_dark());
        window->tick();
        return window;
    }

    /// Reads the plan from the database.
    NightPlan plan() { return store->plan(night).value(); }

private:
    dc::db::test::TempDatabase file_{"night_page"};
    dc::db::Config config_;

protected:
    std::unique_ptr<NightStore> store;
    NightId night{0};
};

/// Checks the action of each program at some times of the night.
TEST_F(NightPageTest, FindsTheActionOfTheHandover) {
    const NightPlan p = plan();
    EXPECT_EQ(handover_status(p, at(-5), "vox").action, Action::none);
    const HandoverStatus vox = handover_status(p, at(182), "vox");
    EXPECT_EQ(vox.action, Action::hand_over);
    EXPECT_EQ(vox.button, "Hand over to Floor");
    EXPECT_EQ(vox.text, "DJ set in Floor starts in 48 min.");
    const HandoverStatus floor = handover_status(p, at(235), "floor");
    EXPECT_EQ(floor.action, Action::take_over);
    EXPECT_EQ(floor.button, "Take the room from Vox");
    EXPECT_EQ(floor.text, "DJ set in Floor waits for Quiz.");
    EXPECT_EQ(handover_status(p, at(235), "roll").action, Action::none);
}

/// Checks a full handover between the two programs.
TEST_F(NightPageTest, HandsOverFromVoxToFloor) {
    auto vox = open("vox", 235);
    auto floor = open("floor", 235);
    ASSERT_TRUE(vox->click("Hand over to Floor"));
    floor->tick();
    const auto* open = floor->page.view().plan.open_handover();
    ASSERT_NE(open, nullptr);
    EXPECT_EQ(open->state, HandoverState::requested);
    EXPECT_NE(floor->find<ui::Label>("Vox ends its song and fades. Then Floor starts."), nullptr);
    // Floor does not wait for Vox.
    ASSERT_TRUE(floor->click("Start Floor now"));
    vox->tick();
    EXPECT_EQ(vox->page.view().plan.current_block(at(235))->app, "floor");
    EXPECT_NE(vox->find<ui::Label>("Floor keeps the room until the end of the night."), nullptr);
}

/// Checks that the other program can take the room with one button.
TEST_F(NightPageTest, TakesTheRoomWithOneButton) {
    auto floor = open("floor", 235);
    ASSERT_TRUE(floor->click("Take the room from Vox"));
    EXPECT_EQ(plan().current_block(at(236))->app, "floor");
}

/// Checks that a person can cancel, and that the button is visible only during a handover.
TEST_F(NightPageTest, CancelsAHandover) {
    auto vox = open("vox", 235);
    EXPECT_FALSE(vox->click("Cancel the handover"));
    ASSERT_TRUE(vox->click("Hand over to Floor"));
    ASSERT_TRUE(vox->click("Cancel the handover"));
    EXPECT_EQ(plan().open_handover(), nullptr);
    EXPECT_EQ(plan().current_block(at(236))->app, "vox");
}

/// Checks the button that moves the rest of the night.
TEST_F(NightPageTest, MovesTheRestOfTheNight) {
    auto vox = open("vox", 100);
    ASSERT_TRUE(vox->click("Move the rest by 5 min"));
    EXPECT_EQ(plan().blocks[1].ends_ms, at(215));
    EXPECT_EQ(plan().blocks[3].starts_ms, at(235));
}

/// Checks a new block, with an end after midnight.
TEST_F(NightPageTest, AddsABlock) {
    auto vox = open("vox", 100);
    dc::venue::NightBlock block;
    block.app = "vox";
    block.starts_ms = at(300);
    block.ends_ms = at(360);
    vox->page.edit_block(block);
    vox->find<ui::TextField>("Name")->set_text("After hours");
    vox->find<ui::TextField>("Start")->set_text("bad");
    ASSERT_TRUE(vox->click("Save"));
    ASSERT_EQ(vox->root.popup_count(), 1U);
    vox->find<ui::TextField>("Start")->set_text("3:00");
    vox->find<ui::TextField>("End")->set_text("4:30");
    ASSERT_TRUE(vox->click("Save"));
    EXPECT_EQ(vox->root.popup_count(), 0U);
    ASSERT_EQ(plan().blocks.size(), 5U);
    EXPECT_EQ(plan().blocks[4].title, "After hours");
    EXPECT_EQ(plan().blocks[4].starts_ms, at(480));
    EXPECT_EQ(plan().blocks[4].ends_ms, at(570));
    EXPECT_NE(vox->page.notice_text().find("outside the night"), std::string::npos);
}

/// Checks that a person can change and remove a block and a moment.
TEST_F(NightPageTest, ChangesAndRemovesRows) {
    auto vox = open("vox", 100);
    vox->page.edit_block(plan().blocks[2]);
    vox->find<ui::TextField>("Name")->set_text("Big quiz");
    ASSERT_TRUE(vox->click("Save"));
    EXPECT_EQ(plan().blocks[2].title, "Big quiz");
    vox->page.edit_block(plan().blocks[2]);
    ASSERT_TRUE(vox->click("Remove"));
    EXPECT_EQ(plan().blocks.size(), 3U);

    vox->page.edit_moment(plan().moments[0]);
    vox->find<ui::TextField>("Time")->set_text("21:00");
    ASSERT_TRUE(vox->click("Save"));
    EXPECT_EQ(plan().moments[0].at_ms, at(120));
    EXPECT_EQ(plan().moments[0].state, dc::venue::MomentState::waiting);
    vox->page.edit_moment(plan().moments[0]);
    ASSERT_TRUE(vox->click("Remove"));
    EXPECT_EQ(plan().moments.size(), 2U);
}

/// Checks a new moment. A message needs a text.
TEST_F(NightPageTest, AddsAMoment) {
    auto vox = open("vox", 100);
    ASSERT_TRUE(vox->click("Add a moment"));
    ASSERT_TRUE(vox->click("Save"));
    ASSERT_EQ(vox->root.popup_count(), 1U);
    vox->find<ui::TextField>("Text")->set_text("Happy birthday");
    vox->find<ui::TextField>("Time")->set_text("0:15");
    ASSERT_TRUE(vox->click("Save"));
    ASSERT_EQ(plan().moments.size(), 4U);
    EXPECT_EQ(plan().moments[2].title, "Happy birthday");
    EXPECT_EQ(plan().moments[2].at_ms, at(315));
}

/// Checks that a new night opens after Save.
TEST_F(NightPageTest, AddsANight) {
    auto vox = open("vox", 100);
    ASSERT_TRUE(vox->click("New night"));
    vox->find<ui::TextField>("Name")->set_text("Saturday");
    vox->find<ui::TextField>("Doors open")->set_text("20:00");
    vox->find<ui::TextField>("Close")->set_text("2:00");
    ASSERT_TRUE(vox->click("Save"));
    const dc::venue::Night& shown = vox->page.view().plan.night;
    EXPECT_EQ(shown.title, "Saturday");
    EXPECT_EQ(shown.venue, "The Anchor");
    EXPECT_EQ(shown.starts_ms, at(60));
    EXPECT_EQ(shown.ends_ms, at(420));
}

/// Checks the series, and that a second one gives a notice.
TEST_F(NightPageTest, RepeatsTheNight) {
    auto vox = open("vox", 100);
    ASSERT_TRUE(vox->click("Repeat this night"));
    ASSERT_TRUE(vox->click("Repeat"));
    ASSERT_EQ(store->series().value().size(), 1U);
    EXPECT_EQ(store->series().value()[0].rule, "FREQ=WEEKLY");
    EXPECT_EQ(vox->page.view().choices.size(), 9U);
    ASSERT_TRUE(vox->click("Repeat this night"));
    ASSERT_TRUE(vox->click("Repeat"));
    EXPECT_NE(vox->page.notice_text().find("already in a series"), std::string::npos);
}

/// Checks that the page works with no night, and that the buttons of a night are off.
TEST_F(NightPageTest, WorksWithoutANight) {
    ASSERT_TRUE(store->remove_night(night).ok());
    auto vox = open("vox", 100);
    EXPECT_FALSE(vox->click("Add a block"));
    EXPECT_NE(vox->find<ui::Label>("Select New night to plan a night."), nullptr);
    EXPECT_TRUE(vox->click("New night"));
}

}  // namespace
