// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// Tests of ScrollView: the range, the wheel, the keys, the scroll bar, clipping and reveal on focus.

#include <memory>

#include <gtest/gtest.h>

#include <deckcast/base/types.hpp>
#include <deckcast/ui/ui.hpp>

#include "test_util.hpp"

namespace dc::ui {
namespace {

/// A root with a 300 × 200 scroll view that holds a column of 20 buttons, 32 pixels high with 8 pixels between.
struct List {
    /// Makes the root, the view and the buttons.
    List() {
        view = &root.set_content(std::make_unique<ScrollView>());
        auto& col = view->set_content(std::make_unique<Stack>(Axis::vertical, 8.0f));
        for (int i = 0; i < 20; ++i) {
            buttons.push_back(&col.emplace<Button>("Track " + std::to_string(i + 1)));
        }
        root.layout({300, 200});
    }

    /// Runs ticks for one second at 60 frames per second, so that a smooth scroll ends.
    void settle() {
        for (int i = 1; i <= 60; ++i) {
            t += 1.0 / 60.0;
            root.tick(t);
        }
    }

    Root root{test::floor_dark()};
    ScrollView* view{nullptr};
    std::vector<Button*> buttons;
    f64 t{0};
};

/// Checks the scroll range: 20 rows of 32 pixels and 19 gaps of 8 pixels, less the view height.
TEST(ScrollView, RangeIsTheContentLessTheView) {
    List l;
    EXPECT_FLOAT_EQ(l.view->max_offset(), 20 * 32 + 19 * 8 - 200);
    EXPECT_EQ(l.view->offset(), 0.0f);
    EXPECT_EQ(l.view->role(), Role::scroll_view);
}

/// Checks that the wheel scrolls smoothly to three lines, and stops at the ends.
TEST(ScrollView, WheelScrollsSmoothly) {
    List l;
    PointerEvent wheel = test::pointer(PointerType::wheel, {100, 100});
    wheel.wheel = {0, 3};
    EXPECT_TRUE(l.root.dispatch(wheel));
    EXPECT_EQ(l.view->offset(), 0.0f);  // The move starts on the next tick.
    l.t += 1.0 / 60.0;
    l.root.tick(l.t);
    EXPECT_GT(l.view->offset(), 0.0f);
    EXPECT_LT(l.view->offset(), 3 * ScrollView::line_step);
    l.settle();
    EXPECT_FLOAT_EQ(l.view->offset(), 3 * ScrollView::line_step);
    EXPECT_FLOAT_EQ(l.buttons[0]->bounds().y, -3 * ScrollView::line_step);
    wheel.wheel = {0, 100};
    l.root.dispatch(wheel);
    l.settle();
    EXPECT_FLOAT_EQ(l.view->offset(), l.view->max_offset());
}

/// Checks that End and Home scroll to the ends when a widget in the view has the focus and does not use them.
TEST(ScrollView, KeysScrollFromAFocusedChild) {
    List l;
    l.root.set_focus(l.buttons[0]);
    EXPECT_TRUE(test::key(l.root, Key::end));
    l.settle();
    EXPECT_FLOAT_EQ(l.view->offset(), l.view->max_offset());
    EXPECT_TRUE(test::key(l.root, Key::home));
    l.settle();
    EXPECT_EQ(l.view->offset(), 0.0f);
}

/// Checks that a drag of the thumb from the top to the bottom of the bar scrolls to the end, and that the bar gets
/// the press, not the button under it.
TEST(ScrollView, ThumbDragScrolls) {
    List l;
    int clicks = 0;
    l.buttons[0]->on_click([&] { ++clicks; });
    test::drag(l.root, {295, 10}, {295, 400});
    EXPECT_FLOAT_EQ(l.view->offset(), l.view->max_offset());
    EXPECT_EQ(clicks, 0);
}

/// Checks that keyboard focus on a hidden button scrolls it into the view.
TEST(ScrollView, FocusRevealsTheWidget) {
    List l;
    l.root.set_focus(l.buttons[12], true);
    const Rect b = l.buttons[12]->bounds();
    EXPECT_GE(b.y, 0.0f);
    EXPECT_LE(b.bottom(), 200.0f);
}

/// Checks that the view paints only the rows that are visible.
TEST(ScrollView, PaintsOnlyVisibleRows) {
    List l;
    SoftwareSurface all({300, 2000});
    Root tall(test::floor_dark());
    auto& col = tall.set_content(std::make_unique<Stack>(Axis::vertical, 8.0f));
    for (int i = 0; i < 20; ++i) {
        col.emplace<Button>("Track " + std::to_string(i + 1));
    }
    tall.layout({300, 2000});
    Painter& p1 = all.begin();
    tall.paint(p1);
    const usize full = p1.draw_count();
    all.end();
    SoftwareSurface view({300, 200});
    Painter& p2 = view.begin();
    l.root.paint(p2);
    EXPECT_LT(p2.draw_count(), full / 2);
    view.end();
}

}  // namespace
}  // namespace dc::ui
