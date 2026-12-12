// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/base/types.hpp>
#include <deckcast/ui/layout.hpp>
#include <deckcast/ui/root.hpp>

#include <gtest/gtest.h>

#include "test_util.hpp"

namespace dc::ui {
namespace {

/// A widget with a fixed size, for layout tests.
std::unique_ptr<Widget> box(f32 w, f32 h) {
    auto b = std::make_unique<Widget>();
    b->set_fixed_size({w, h});
    return b;
}

/// Checks a row: children from left to right with the gap and the padding.
TEST(Stack, RowPlacesChildren) {
    Root root(test::floor_dark());
    auto& row = root.set_content(std::make_unique<Stack>(Axis::horizontal, 10.0f));
    row.set_padding(Insets::all(5)).set_align(Align::start);
    auto& a = row.add(box(20, 30));
    auto& b = row.add(box(40, 10));
    EXPECT_EQ(row.measure(root.context(), {500, 500}), (Size{5 + 20 + 10 + 40 + 5, 5 + 30 + 5}));
    root.layout({200, 100});
    EXPECT_EQ(a.bounds(), (Rect{5, 5, 20, 30}));
    EXPECT_EQ(b.bounds(), (Rect{35, 5, 40, 10}));
}

/// Checks flex: the free space goes to the children with flex, in proportion.
TEST(Stack, FlexSharesFreeSpace) {
    Root root(test::floor_dark());
    auto& col = root.set_content(std::make_unique<Stack>(Axis::vertical, 0.0f));
    auto& fixed = col.add(box(10, 20));
    auto& one = col.add(box(10, 0));
    one.set_flex(1);
    auto& three = col.add(box(10, 0));
    three.set_flex(3);
    root.layout({100, 100});
    EXPECT_EQ(fixed.bounds(), (Rect{0, 0, 100, 20}));  // Stretch across.
    EXPECT_EQ(one.bounds(), (Rect{0, 20, 100, 20}));
    EXPECT_EQ(three.bounds(), (Rect{0, 40, 100, 60}));
}

/// Checks the alignment across the axis and the justification along it.
TEST(Stack, AlignAndJustify) {
    Root root(test::floor_dark());
    auto& row = root.set_content(std::make_unique<Stack>(Axis::horizontal, 0.0f));
    row.set_align(Align::center).set_justify(Justify::center);
    auto& a = row.add(box(20, 10));
    root.layout({100, 50});
    EXPECT_EQ(a.bounds(), (Rect{40, 20, 20, 10}));

    row.set_align(Align::end).set_justify(Justify::end);
    root.layout({100, 50});
    EXPECT_EQ(a.bounds(), (Rect{80, 40, 20, 10}));

    row.set_justify(Justify::space_between);
    auto& b = row.add(box(20, 10));
    root.layout({100, 50});
    EXPECT_EQ(a.bounds().x, 0);
    EXPECT_EQ(b.bounds().x, 80);
}

/// Checks that hidden children take no space.
TEST(Stack, HiddenChildrenTakeNoSpace) {
    Root root(test::floor_dark());
    auto& row = root.set_content(std::make_unique<Stack>(Axis::horizontal, 10.0f));
    row.set_align(Align::start);
    auto& a = row.add(box(20, 10));
    a.set_visible(false);
    auto& b = row.add(box(20, 10));
    root.layout({100, 50});
    EXPECT_EQ(b.bounds().x, 0);
}

/// Checks a grid: equal columns and rows as tall as their tallest child.
TEST(Grid, PlacesCells) {
    Root root(test::floor_dark());
    auto& grid = root.set_content(std::make_unique<Grid>(2, 10.0f));
    auto& a = grid.add(box(10, 20));
    auto& b = grid.add(box(10, 30));
    auto& c = grid.add(box(10, 5));
    root.layout({110, 200});
    EXPECT_EQ(a.bounds(), (Rect{0, 0, 50, 30}));
    EXPECT_EQ(b.bounds(), (Rect{60, 0, 50, 30}));
    EXPECT_EQ(c.bounds(), (Rect{0, 40, 50, 5}));
    EXPECT_EQ(grid.measure(root.context(), {110, 200}).height, 30 + 10 + 5);
}

/// Checks that hidden children take no cell: the next visible child moves up into the free cell.
TEST(Grid, SkipsHiddenCells) {
    Root root(test::floor_dark());
    auto& grid = root.set_content(std::make_unique<Grid>(2, 10.0f));
    auto& a = grid.add(box(10, 20));
    grid.add(box(10, 30)).set_visible(false);
    auto& c = grid.add(box(10, 5));
    root.layout({110, 200});
    EXPECT_EQ(a.bounds(), (Rect{0, 0, 50, 20}));
    EXPECT_EQ(c.bounds(), (Rect{60, 0, 50, 20}));
    EXPECT_EQ(grid.measure(root.context(), {110, 200}).height, 20);
}

/// Checks a card: padding of 20, the body below the title, centered in the free height.
TEST(Card, PlacesBodyBelowHeader) {
    Root root(test::floor_dark());
    auto& card = root.set_content(std::make_unique<Card>("Knob", "Floor"));
    auto& body = card.set_body(box(40, 40));
    const Size s = card.measure(root.context(), {400, 400});
    EXPECT_GT(s.height, 40 + 40 + 16);
    root.layout(s);
    EXPECT_EQ(body.bounds().x, 20);
    EXPECT_GT(body.bounds().y, 20 + 16);
    EXPECT_EQ(card.accessible_name(), "Knob");
    EXPECT_EQ(card.role(), Role::group);
}

}  // namespace
}  // namespace dc::ui
