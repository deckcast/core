// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/venue_ui/night_timeline.hpp>

#include "sample_night.hpp"
#include "test_util.hpp"

#include <gtest/gtest.h>

#include <memory>
#include <vector>

namespace {

using namespace dc::venue_ui;
using dc::venue::BlockId;
using dc::venue::NightBlock;
using dc::venue::NightPlan;
using dc::venue_ui::test::at;
namespace ui = dc::ui;

/// A window with one time line of 1000 pixels, for a night of 1000 minutes.
struct Fixture {
    ui::Root root{ui::test::floor_dark()};
    NightTimeline& line{root.set_content(std::make_unique<NightTimeline>(VenueClock()))};
    std::vector<BlockId> opened;

    /// Shows two blocks.
    Fixture() {
        NightPlan plan;
        plan.night = {1, "Night", "", at(0), at(1000)};
        plan.blocks = {{7, 1, dc::venue::BlockKind::karaoke, "vox", "Karaoke", "", at(0), at(400)},
                       {8, 1, dc::venue::BlockKind::dj_set, "floor", "", "", at(400), at(1000)}};
        line.set_plan(plan);
        line.on_open([this](const NightBlock& b) { opened.push_back(b.id); });
        root.layout({1000, 200});
    }
};

/// Checks that the length of a block shows its time.
TEST(NightTimeline, PutsTheBlocksInProportion) {
    Fixture f;
    EXPECT_FLOAT_EQ(f.line.x_of(at(500)), 500.0F);
    EXPECT_FLOAT_EQ(f.line.block_rect(0).x, 0.0F);
    EXPECT_FLOAT_EQ(f.line.block_rect(1).x, 400.0F);
    EXPECT_NEAR(f.line.block_rect(1).right(), 1000.0F, 4.0F);
}

/// Checks that a block before the night makes the line longer.
TEST(NightTimeline, ShowsABlockOutsideTheNight) {
    Fixture f;
    NightPlan plan;
    plan.night = {1, "Night", "", at(0), at(100)};
    plan.blocks = {{7, 1, {}, "", "", "", at(-100), at(100)}};
    f.line.set_plan(plan);
    EXPECT_FLOAT_EQ(f.line.x_of(at(0)), 500.0F);
}

/// Checks one click, a double click, and a click beside the blocks.
TEST(NightTimeline, SelectsAndOpensWithThePointer) {
    Fixture f;
    ui::test::click(f.root, f.line.block_rect(1).center());
    ASSERT_NE(f.line.selected(), nullptr);
    EXPECT_EQ(f.line.selected()->id, 8);
    EXPECT_TRUE(f.opened.empty());
    ui::test::click(f.root, f.line.block_rect(0).center(), 2);
    EXPECT_EQ(f.opened, (std::vector<BlockId>{7}));
    ui::test::click(f.root, {500, 2});
    EXPECT_EQ(f.line.selected()->id, 7);
}

/// Checks the keys, and the text for screen readers.
TEST(NightTimeline, SelectsAndOpensWithTheKeys) {
    Fixture f;
    f.root.set_focus(&f.line);
    EXPECT_EQ(f.line.accessible_value(), "2 blocks");
    EXPECT_FALSE(ui::test::key(f.root, ui::Key::enter));
    ui::test::key(f.root, ui::Key::right);
    EXPECT_EQ(f.line.accessible_value(), "Karaoke, Vox, 19:00 to 01:40");
    ui::test::key(f.root, ui::Key::right);
    ui::test::key(f.root, ui::Key::right);
    ui::test::key(f.root, ui::Key::enter);
    EXPECT_EQ(f.opened, (std::vector<BlockId>{8}));
    ui::test::key(f.root, ui::Key::left);
    EXPECT_EQ(f.line.selected()->id, 7);
}

/// Checks that the selection goes away with its block.
TEST(NightTimeline, ForgetsARemovedBlock) {
    Fixture f;
    ui::test::click(f.root, f.line.block_rect(0).center());
    f.line.set_plan({});
    EXPECT_EQ(f.line.selected(), nullptr);
    f.root.set_focus(&f.line);
    EXPECT_FALSE(ui::test::key(f.root, ui::Key::right));
}

}  // namespace
