// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include "station_test.hpp"

#include <string>

namespace {

using namespace dc::broadcast_ui;
using namespace dc::broadcast_ui::test;
using dc::usize;
using dc::broadcast::SlotKind;
using dc::broadcast::StartMode;
namespace ui = dc::ui;

/// The page of the clockwheels with the wheel "Daytime".
class ClockwheelPageTest : public StationPageTest<ClockwheelPage> {
protected:
    /// Gives a cell of the table with the slots.
    std::string cell(usize row, usize column) { return window.find<StateTable>("Slots")->text(row, column); }
};

/// Checks the cells of the slots, the categories and the rules.
TEST_F(ClockwheelPageTest, ShowsTheHour) {
    EXPECT_EQ(cell(0, 1), "Fixed item");
    EXPECT_EQ(cell(0, 2), "News on the hour");
    EXPECT_EQ(cell(0, 3), "Hard");
    EXPECT_EQ(cell(2, 0), ":03:08");
    EXPECT_EQ(cell(8, 0), ":25");
    const auto* categories = window.find<StateTable>("Categories");
    EXPECT_EQ(categories->text(0, 0), "Current");
    EXPECT_EQ(categories->text(0, 2), "50%");
    EXPECT_EQ(categories->text(3, 0), "Adverts");
    EXPECT_EQ(categories->text(3, 1), "0");
    const auto* strip = window.find<HourStrip>("The hour");
    EXPECT_NEAR(strip->part_rect(8).x - strip->bounds().x, strip->bounds().width * 25 / 60, 0.5);
}

/// Checks the first clockwheel of a new channel: it is the usual one.
TEST_F(ClockwheelPageTest, MakesAClockwheel) {
    const auto id = other->plans->save(dc::broadcast::Channel{0, {}, "New", "UTC"}).value();
    window.page_link->show_channel(id);
    window.settle();
    EXPECT_FALSE(window.click("Add from a category"));
    ASSERT_TRUE(window.click("New clockwheel"));
    window.type("Name", "Night");
    ASSERT_TRUE(window.click("Save"));
    ASSERT_NE(window.page.wheel(), nullptr);
    EXPECT_EQ(window.page.wheel()->name, "Night");
    EXPECT_EQ(window.page.view().plan.rules.clockwheel, window.page.wheel()->id);
}

/// Checks that a copy has the slots and shows at once, and that Remove goes back to the usual one.
TEST_F(ClockwheelPageTest, DuplicatesAndRemoves) {
    ASSERT_TRUE(window.click("Duplicate"));
    window.type("Name", "Daytime");
    ASSERT_TRUE(window.click("Save"));
    window.type("Name", "Evening");
    ASSERT_TRUE(window.click("Save"));
    EXPECT_EQ(window.page.wheel()->name, "Evening");
    EXPECT_EQ(window.page.wheel()->slots, sample_slots());
    ASSERT_TRUE(window.click("Change the name"));
    ASSERT_TRUE(window.click("Remove"));
    EXPECT_EQ(window.page.wheel()->name, "Daytime");
}

/// Checks a new slot after the selected one.
TEST_F(ClockwheelPageTest, AddsASlot) {
    window.select("Slots", 0);
    ASSERT_TRUE(window.click("Add from a category"));
    window.choose("Category", 4);
    window.choose("Items", 1);
    window.type("Length", "0:90");
    ASSERT_TRUE(window.click("Save"));
    window.type("Length", "1:30");
    window.choose("Start", 1);
    window.type("Time", "3:30");
    ASSERT_TRUE(window.click("Save"));
    const auto slot = window.page.wheel()->slots[1];
    EXPECT_EQ(slot.kind, SlotKind::fill);
    EXPECT_EQ(slot.category, "Recurrent");
    EXPECT_EQ(slot.length_ms, 90 * second);
    EXPECT_EQ(slot.start, StartMode::hard);
    EXPECT_EQ(slot.offset_ms, 210 * second);
    EXPECT_EQ(window.find<StateTable>("Slots")->row(), 1U);
}

/// Checks the slots that do not pick from a category.
TEST_F(ClockwheelPageTest, AddsFixedAndLiveSlots) {
    window.select("Slots", 1);
    ASSERT_TRUE(window.click("Add a fixed item"));
    window.find<ItemPicker>("Add a fixed item")->search("station 2");
    ASSERT_TRUE(window.click("Select"));
    EXPECT_EQ(cell(2, 2), "Station ID 2");
    ASSERT_TRUE(window.click("Add a live item"));
    window.choose("Kind", 1);
    window.type("Source", "Logo");
    window.type("Length", "");
    ASSERT_TRUE(window.click("Save"));
    EXPECT_EQ(cell(3, 1), "+ Graphic");
    EXPECT_EQ(cell(3, 4), "To the end");
}

/// Checks a move and a removal.
TEST_F(ClockwheelPageTest, MovesAndRemovesASlot) {
    const auto slots = sample_slots();
    window.select("Slots", 3);
    ASSERT_TRUE(window.click("Move down"));
    EXPECT_EQ(window.page.wheel()->slots[4], slots[3]);
    EXPECT_EQ(window.find<StateTable>("Slots")->row(), 4U);
    ASSERT_TRUE(window.click("Move up"));
    ASSERT_TRUE(window.click("Remove"));
    EXPECT_EQ(window.page.wheel()->slots.size(), slots.size() - 1);
}

/// Checks that a page with old slots does not write over the change of a different program.
TEST_F(ClockwheelPageTest, SeesAChangeOfAnotherProgram) {
    auto wheel = plan().clockwheels.front();
    wheel.slots.pop_back();
    ASSERT_TRUE(other->plans->save(wheel).ok());
    window.select("Slots", 0);
    ASSERT_TRUE(window.click("Remove"));
    EXPECT_NE(window.page.notice_text().find("changed at the same time"), std::string::npos);
    EXPECT_EQ(plan().clockwheels.front().slots, wheel.slots);
}

/// Checks the weight of a category that had none.
TEST_F(ClockwheelPageTest, ChangesAWeight) {
    window.select("Categories", 4);
    ASSERT_TRUE(window.click("Change the weight"));
    window.type("Weight", "x");
    ASSERT_TRUE(window.click("Save"));
    window.type("Weight", "10");
    ASSERT_TRUE(window.click("Save"));
    EXPECT_EQ(window.find<StateTable>("Categories")->text(3, 0), "Jingles");
    EXPECT_EQ(window.find<StateTable>("Categories")->text(3, 2), "50%");
}

/// Checks the rules, and that the weights stay.
TEST_F(ClockwheelPageTest, ChangesTheRules) {
    ASSERT_TRUE(window.click("Change the rules"));
    window.type("Artist", "90");
    window.choose("Usual clockwheel", 0);
    ASSERT_TRUE(window.click("Save"));
    const auto rules = plan().rules;
    EXPECT_EQ(rules.separation.artist_ms, 90 * minute);
    EXPECT_EQ(rules.clockwheel, 0);
    EXPECT_EQ(rules.weights.size(), 3U);
}

}  // namespace
