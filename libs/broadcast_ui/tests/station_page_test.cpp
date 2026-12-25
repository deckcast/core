// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include "station_test.hpp"

#include <deckcast/broadcast_ui/station_fields.hpp>

#include <string>

namespace {

using namespace dc::broadcast_ui;
using namespace dc::broadcast_ui::test;
using dc::usize;
namespace ui = dc::ui;

/// Checks the first start of a program: a person makes the first channel, and then the page shows it.
TEST(StationPage, MakesTheFirstChannel) {
    const dc::db::test::TempDatabase file("broadcast_ui");
    PageWindow<ClockwheelPage> window(file.config(), 0, ui::Theme::make(ui::Product::roll, ui::Mode::dark),
                                      {.kind = dc::broadcast::ChannelKind::tv});
    window.tick();
    EXPECT_FALSE(window.page.view().has_channel());
    EXPECT_EQ(window.find<ui::Button>("New clockwheel"), nullptr);

    window.choose("Channel", 1);
    window.type("Name", "TV 1");
    window.type("Time zone", "Nowhere/City");
    ASSERT_TRUE(window.click("Save"));
    EXPECT_NE(window.find<ui::TextField>("Time zone"), nullptr) << "The dialog must stay open.";
    window.type("Time zone", "UTC");
    window.choose("Frame rate", 1);
    ASSERT_TRUE(window.click("Save"));

    const StationView& view = window.page.view();
    ASSERT_TRUE(view.has_channel());
    EXPECT_EQ(view.plan.channel.name, "TV 1");
    EXPECT_EQ(view.plan.channel.kind, dc::broadcast::ChannelKind::tv);
    EXPECT_EQ(view.plan.rules.rate, (dc::broadcast::TickRate{30'000, 1001}));
    EXPECT_NE(window.find<ui::Button>("New clockwheel"), nullptr);
}

/// Checks that a change of the channel keeps its settings.
TEST(StationPage, ChangesTheChannel) {
    const dc::db::test::TempDatabase file("broadcast_ui");
    auto other = std::move(Station::open(file.config(), "other")).value();
    const auto channel = add_channel(*other->plans, dc::broadcast::ChannelKind::radio);
    PageWindow<ClockwheelPage> window(file.config(), 0, ui::Theme::make(ui::Product::air, ui::Mode::dark));
    window.tick();
    ASSERT_TRUE(window.click("Change the channel"));
    window.type("Name", "Station 2");
    ASSERT_TRUE(window.click("Save"));
    const auto plan = other->plans->plan(channel).value();
    EXPECT_EQ(plan.channel.name, "Station 2");
    EXPECT_EQ(plan.rules.weights.size(), 3U);
    EXPECT_EQ(plan.rules.rate, dc::broadcast::TickRate{});
}

/// Checks the search: all the words, in any text, without case.
TEST(StationFields, FindsItems) {
    const Library library = sample_library(40);
    EXPECT_EQ(find_items(*library, "", 10).size(), 10U);
    const auto found = find_items(*library, " OPEN  rafters ", 100);
    ASSERT_FALSE(found.empty());
    for (const usize index : found) {
        EXPECT_EQ((*library)[index].artist, "The Rafters");
    }
    EXPECT_TRUE(find_items(*library, "open xyz", 100).empty());
}

}  // namespace
